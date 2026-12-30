#include "Processor.h"
#include "Editor.h"
#include "Mp3Import.h"
#include <algorithm>
#include <cmath>

namespace chop
{
Processor::Processor() : AudioProcessor(BusesProperties().withOutput("Master", juce::AudioChannelSet::stereo(), true)
    .withOutput("Out 3-4", juce::AudioChannelSet::stereo(), false).withOutput("Out 5-6", juce::AudioChannelSet::stereo(), false)
    .withOutput("Out 7-8", juce::AudioChannelSet::stereo(), false).withOutput("Out 9-10", juce::AudioChannelSet::stereo(), false)
    .withOutput("Out 11-12", juce::AudioChannelSet::stereo(), false).withOutput("Out 13-14", juce::AudioChannelSet::stereo(), false)
    .withOutput("Out 15-16", juce::AudioChannelSet::stereo(), false))
{
    current = std::make_shared<State>();
    realtime.store(current.get());
}
Processor::~Processor() { ++separationGeneration; ++importGeneration; workers.removeAllJobs(true, -1); }
void Processor::prepareToPlay(double rate, int) { sampleRate = rate; voices = {}; }
void Processor::releaseResources()
{
    voices = {};
    peak.store(0); leftPeak.store(0); rightPeak.store(0);
    currentSample.store(-1); currentSource.store(-1);
    for (auto& value : stemPeaks) value.store(0);
    for (auto& active : activePads) active.store(false);
}
bool Processor::isBusesLayoutSupported(const BusesLayout& layout) const
{
    if (layout.getMainOutputChannelSet() != juce::AudioChannelSet::stereo()) return false;
    for (const auto& channels : layout.outputBuses)
        if (!channels.isDisabled() && channels != juce::AudioChannelSet::stereo()) return false;
    return true;
}
std::shared_ptr<const State> Processor::snapshot() const { std::lock_guard<std::mutex> lock(stateMutex); return current; }
void Processor::publish(std::shared_ptr<State> next)
{
    retired.push_back(std::move(current));
    current = std::move(next);
    realtime.store(current.get(), std::memory_order_seq_cst);
    const auto* inUse = hazard.load(std::memory_order_seq_cst);
    retired.erase(std::remove_if(retired.begin(), retired.end(), [inUse](const auto& p) { return p.get() != inUse; }), retired.end());
}
void Processor::update(const std::function<void(State&)>& apply)
{
    std::lock_guard<std::mutex> lock(stateMutex);
    auto next = std::make_shared<State>(*current);
    apply(*next);
    publish(std::move(next));
}
void Processor::assignSlices(State& state)
{
    const auto* source = state.focusedAudio();
    if (!source) return;
    auto points = chopPoints(*source, state.mode, state.count, state.bpm, state.sensitivity, state.snap);
    for (int i = 0; i < 64; ++i)
    {
        auto& pad = state.pads[static_cast<size_t>(i)];
        if (i + 1 < static_cast<int>(points.size())) { pad.start = points[static_cast<size_t>(i)]; pad.end = points[static_cast<size_t>(i + 1)]; pad.source = state.focus; }
        else { pad.start = pad.end = 0; }
    }
}
void Processor::rechop()
{
    if (snapshot()->mode == ChopMode::beatKit) { generateBeatKit(); return; }
    update([this](State& s) { assignSlices(s); });
}
void Processor::focusSource(int source)
{
    update([this, source](State& s) {
        if (!s.audioFor(source)) return;
        const int former = s.focus;
        s.focus = source;
        if (s.mode == ChopMode::beatKit)
        {
            if (source > 0) s.bank = source - 1;
            return;
        }
        if (former == source) return;
        if (s.mode != ChopMode::manual) { assignSlices(s); return; }
        const int shift = (former > 0 ? s.stemOffset : 0) - (source > 0 ? s.stemOffset : 0);
        const int length = s.audioFor(source)->audio.getNumSamples();
        for (auto& p : s.pads)
            if (p.source == former && p.end > p.start)
            {
                p.start = juce::jlimit(0, length, p.start + shift);
                p.end = juce::jlimit(p.start, length, p.end + shift);
                p.source = source;
            }
    });
}
void Processor::importFile(const juce::File& file)
{
    const auto generation = ++importGeneration;
    cancelSeparation();
    busy.store(true);
    { std::lock_guard<std::mutex> lock(statusMutex); status = "Analysing " + file.getFileName(); }
    workers.addJob([this, file, generation] {
        auto setStatus = [this, generation](juce::String message) {
            std::lock_guard<std::mutex> lock(statusMutex);
            if (generation != importGeneration.load()) return;
            status = std::move(message); busy.store(false);
        };
        auto source = std::make_shared<AudioSource>();
        source->name = file.getFileName();
        constexpr int maxFrames = 48000000;
        if (file.hasFileExtension("mp3"))
        {
            const auto error = decodeMp3(file, *source, maxFrames);
            if (error.isNotEmpty()) { setStatus(error); return; }
        }
        else
        {
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
            if (!reader || reader->lengthInSamples <= 1 || reader->lengthInSamples > maxFrames || reader->sampleRate <= 0)
            { setStatus("Unsupported or oversized audio file"); return; }
            source->sampleRate = reader->sampleRate;
            source->audio.setSize(static_cast<int>(std::min(2u, reader->numChannels)), static_cast<int>(reader->lengthInSamples));
            if (!reader->read(&source->audio, 0, source->audio.getNumSamples(), 0, true, true)) { setStatus("Audio decoding failed"); return; }
        }
        analyse(*source);
        {
            std::lock_guard<std::mutex> lock(stateMutex);
            if (generation != importGeneration.load()) return;
            auto next = std::make_shared<State>(*current);
            next->source = source; next->stems = {}; next->focus = 0; next->stemOffset = 0; next->stemMute = {}; next->stemSolo = {}; next->stemVolume = {1,1,1,1}; ++next->sourceGeneration;
            next->bpm = source->bpm; next->mode = ChopMode::smart; next->count = 16; next->bank = 0;
            assignSlices(*next); publish(std::move(next));
        }
        setStatus("Ready - " + source->name);
    });
}
void Processor::cancelSeparation()
{
    ++separationGeneration;
    separating.store(false);
    stemProgress.store(0);
}
void Processor::separateStems(const juce::File& model, int requestedFocus) { startStemJob(model, false, requestedFocus); }
void Processor::generateBeatKit(const juce::File& model) { startStemJob(model, true); }
void Processor::startStemJob(const juce::File& model, bool makeKit, int requestedFocus)
{
    auto previous = snapshot();
    if (!previous->source || busy.load() || separating.exchange(true)) return;
    const auto generation = ++separationGeneration;
    stemProgress.store(0);
    { std::lock_guard<std::mutex> lock(statusMutex); status = "Separating the entire recording"; }
    workers.addJob([this, previous, model, generation, makeKit, requestedFocus] {
        auto report = [this,generation](float progress) {
            if (separationGeneration.load()!=generation) return false;
            stemProgress.store(progress); return true;
        };
        auto finish = [this,generation](juce::String message) {
            std::lock_guard<std::mutex> lock(statusMutex);
            if (separationGeneration.load()!=generation) return;
            status=std::move(message); separating.store(false);
        };
        try
        {
            const bool reuse = makeKit && previous->hasFullStems();
            auto stems = reuse ? previous->stems : separateAudio(*previous->source, model, report);
            if (!stems[0] || separationGeneration.load()!=generation) return;
            std::array<std::vector<SampleRange>, 4> kit;
            int kitCount = 0;
            if (makeKit)
            {
                { std::lock_guard<std::mutex> lock(statusMutex); if(separationGeneration.load()!=generation)return; status="Selecting beat-kit samples"; }
                const auto region = findBeatWindow(*previous->source, previous->bpm);
                if (region.end <= region.start) throw std::runtime_error("No usable audio passage found");
                for (int i = 0; i < 4; ++i)
                {
                    if (!report(0.99f)) return;
                    const auto& stem = *stems[static_cast<size_t>(i)];
                    AudioSource excerpt;
                    excerpt.sampleRate=stem.sampleRate;
                    excerpt.audio.setSize(stem.audio.getNumChannels(),region.end-region.start);
                    for(int ch=0;ch<excerpt.audio.getNumChannels();++ch)
                        excerpt.audio.copyFrom(ch,0,stem.audio,ch,region.start,region.end-region.start);
                    analyse(excerpt);
                    auto& ranges=kit[static_cast<size_t>(i)];
                    ranges=findBeatSamples(excerpt,i+1,previous->bpm,previous->snap);
                    for(auto& range:ranges){range.start+=region.start;range.end+=region.start;}
                    kitCount += static_cast<int>(ranges.size());
                }
            }
            {
                std::lock_guard<std::mutex> lock(stateMutex);
                if (separationGeneration.load()!=generation || current->source!=previous->source) return;
                auto next=std::make_shared<State>(*current);
                const int oldOffset = next->stemOffset;
                next->stems=std::move(stems); next->stemOffset = 0; ++next->sourceGeneration;
                if (makeKit)
                {
                    next->mode = ChopMode::beatKit; next->count = 64; next->bank = 0; next->focus = 1;
                    for (int bank = 0; bank < 4; ++bank)
                    {
                        const auto& ranges = kit[static_cast<size_t>(bank)];
                        for (int i = 0; i < 16; ++i)
                        {
                            auto& pad = next->pads[static_cast<size_t>(bank * 16 + i)];
                            pad.start = pad.end = 0; pad.source = bank + 1;
                            if (i < static_cast<int>(ranges.size()))
                            { pad.start = ranges[static_cast<size_t>(i)].start; pad.end = ranges[static_cast<size_t>(i)].end; }
                        }
                    }
                    next->stemMute = {}; next->stemSolo = {};
                }
                else
                {
                    for (auto& pad : next->pads)
                        if (pad.source > 0)
                        {
                            const int length = next->audioFor(pad.source)->audio.getNumSamples();
                            if (pad.end<=pad.start) continue;
                            pad.start = juce::jlimit(0, length, pad.start + oldOffset);
                            pad.end = juce::jlimit(pad.start, length, pad.end + oldOffset);
                        }
                    if (next->mode != ChopMode::beatKit)
                    {
                        next->focus = juce::jlimit(1, 4, requestedFocus);
                        if (next->mode != ChopMode::manual) assignSlices(*next);
                        else
                        {
                            const int length = next->focusedAudio()->audio.getNumSamples();
                            for (auto& pad : next->pads)
                                if (pad.source == 0 && pad.end > pad.start)
                                { pad.start = juce::jlimit(0, length, pad.start); pad.end = juce::jlimit(pad.start, length, pad.end); pad.source = next->focus; }
                        }
                    }
                    else { next->focus=juce::jlimit(1,4,requestedFocus);next->bank=next->focus-1; }
                }
                publish(std::move(next));
            }
            stemProgress.store(1);
            finish(makeKit ? "Beat kit ready - " + juce::String(kitCount) + " samples" : "Four full-length stems ready");
        }
        catch (const std::exception& error) { finish("Stem separation failed: " + juce::String(error.what())); }
    });
}
juce::String Processor::statusText() const { std::lock_guard<std::mutex> lock(statusMutex); return status; }
void Processor::moveBoundary(int padIndex, int sample)
{
    update([=](State& s) mutable {
        const auto* source=s.focusedAudio();
        if (!source || padIndex < 0 || padIndex >= 64) return;
        if (s.mode == ChopMode::beatKit)
        {
            auto& pad = s.pads[static_cast<size_t>(padIndex)];
            if (pad.source != s.focus || pad.end <= 1) return;
            if (s.snap) sample = zeroCrossing(*source, sample);
            pad.start = juce::jlimit(0, pad.end - 1, sample);
            return;
        }
        if (padIndex == 0) return;
        auto& left = s.pads[static_cast<size_t>(padIndex - 1)]; auto& right = s.pads[static_cast<size_t>(padIndex)];
        if (right.end <= left.start + 1 || left.source != s.focus || right.source != s.focus) return;
        if (s.snap) sample = zeroCrossing(*source, sample);
        const int point = juce::jlimit(left.start + 1, right.end - 1, sample);
        left.end = right.start = point;
        s.mode = ChopMode::manual;
    });
}
void Processor::addBoundary(int sample)
{
    update([=](State& s) mutable {
        const auto* source=s.focusedAudio();
        if (!source || s.count >= 64 || s.mode == ChopMode::beatKit) return;
        if (s.snap) sample = zeroCrossing(*source, sample);
        for (int i = 0; i < s.count; ++i)
        {
            auto& pad = s.pads[static_cast<size_t>(i)];
            if (sample <= pad.start || sample >= pad.end || pad.source != s.focus) continue;
            for (int j = s.count; j > i + 1; --j) s.pads[static_cast<size_t>(j)] = s.pads[static_cast<size_t>(j - 1)];
            auto& newPad = s.pads[static_cast<size_t>(i + 1)];
            newPad = pad; newPad.start = sample; pad.end = sample;
            for (int j = i + 1; j <= s.count; ++j) s.pads[static_cast<size_t>(j)].note = 36 + j % 16;
            ++s.count; s.mode = ChopMode::manual; return;
        }
    });
}
void Processor::removeBoundary(int pad)
{
    update([=](State& s) {
        if (s.mode == ChopMode::beatKit)
        {
            if (pad >= 0 && pad < 64) s.pads[static_cast<size_t>(pad)].start = s.pads[static_cast<size_t>(pad)].end = 0;
            return;
        }
        if (pad <= 0 || pad >= s.count || s.pads[static_cast<size_t>(pad - 1)].source != s.pads[static_cast<size_t>(pad)].source) return;
        s.pads[static_cast<size_t>(pad - 1)].end = s.pads[static_cast<size_t>(pad)].end;
        for (int j = pad; j + 1 < s.count; ++j) { s.pads[static_cast<size_t>(j)] = s.pads[static_cast<size_t>(j + 1)]; s.pads[static_cast<size_t>(j)].note = 36 + j % 16; }
        --s.count; s.pads[static_cast<size_t>(s.count)] = {}; s.pads[static_cast<size_t>(s.count)].note = 36 + s.count % 16;
        s.mode = ChopMode::manual;
    });
}
void Processor::triggerPad(int pad, bool down)
{
    const auto write = eventWrite.load(std::memory_order_relaxed);
    if (write - eventRead.load(std::memory_order_acquire) >= events.size()) return;
    events[write % events.size()] = {pad, down}; eventWrite.store(write + 1, std::memory_order_release);
}
void Processor::applyMidiLearn()
{
    const int note = learnedNote.exchange(-1);
    if (note < 0) return;
    const int pad = learnPad.exchange(-1);
    if (pad >= 0 && pad < 64) update([=](State& s) { s.pads[static_cast<size_t>(pad)].note = note; });
}
void Processor::startVoice(const State& s, int pad, int note, float velocity)
{
    if (!s.source || pad < 0 || pad >= 64) return;
    const auto& p = s.pads[static_cast<size_t>(pad)];
    const auto* source = s.audioFor(p.source);
    if (!source || p.end <= p.start || p.end > source->audio.getNumSamples()) return;
    for (auto& v : voices)
    {
        if (!v.source) continue;
        if (s.monoPads) { v.releasing = true; v.monoChoked = true; }
        else if (p.choke != 0 && p.choke == v.settings.choke) v.releasing = true;
    }
    auto* voice = &voices.front();
    for (auto& v : voices) { if (!v.source) { voice = &v; break; } if (v.elapsed > voice->elapsed) voice = &v; }
    *voice = {};
    voice->source = source; voice->settings = p; voice->pad = pad; voice->note = note;
    voice->triggerOrder = ++nextTriggerOrder;
    voice->velocity = s.fullLevel ? 1.0f : velocity;
    voice->position = p.reverse ? p.end - 1 : p.start;
    voice->step = source->sampleRate / sampleRate * std::pow(2.0, (p.pitch + p.fine * 0.01) / 12.0);
    const double stretch = s.sync ? s.bpm / hostTempo : p.stretch;
    voice->duration = (p.end - p.start) * sampleRate / source->sampleRate * juce::jlimit(0.25, 4.0, stretch);
    voice->duration = std::max(1.0, voice->duration);
}
void Processor::stopVoice(int note, int pad)
{
    for (auto& v : voices) if (v.source && v.settings.gate && (pad >= 0 ? v.pad == pad : v.note == note)) v.releasing = true;
}
void Processor::render(const State& state, juce::AudioBuffer<float>& output, int start, int count)
{
    const bool solo = std::any_of(state.stemSolo.begin(),state.stemSolo.end(),[](bool value){return value;});
    std::array<float,4> mixerGains{};
    bool mixerChanged = solo;
    for (size_t i=0;i<mixerGains.size();++i)
    {
        mixerGains[i]=state.stemMute[i]||(solo&&!state.stemSolo[i])?0.0f:state.stemVolume[i];
        mixerChanged=mixerChanged||mixerGains[i]!=1.0f;
    }
    const bool canRemix=mixerChanged&&state.hasFullStems();
    for (auto& v : voices)
    {
        if (!v.source) continue;
        const auto& p = v.settings;
        float stemGain=1;
        if(p.source>0 && p.source<=4)
            stemGain=mixerGains[static_cast<size_t>(p.source-1)];
        else if(solo&&!canRemix) stemGain=0;
        const bool remixOriginal=p.source==0&&canRemix;
        const auto& audio = v.source->audio;
        const double attackSamples = std::max(1.0, p.attack * sampleRate), releaseSamples = std::max(1.0, p.release * sampleRate);
        const double naturalDuration = (p.end - p.start) * sampleRate / v.source->sampleRate;
        const bool stretching = std::abs(v.duration / naturalDuration - 1.0) > 0.01;
        auto read = [&](int channel, double position) {
            position = juce::jlimit(static_cast<double>(p.start), static_cast<double>(p.end - 1), position);
            const int index = static_cast<int>(position), next = std::min(index + 1, p.end - 1);
            const float fraction = static_cast<float>(position - index);
            auto interpolate=[&](const juce::AudioBuffer<float>& buffer){
                const int ch=std::min(channel,buffer.getNumChannels()-1);
                return buffer.getSample(ch,index)*(1-fraction)+buffer.getSample(ch,next)*fraction;
            };
            if(!remixOriginal)return interpolate(audio);
            float mixed=0;
            for(size_t stem=0;stem<mixerGains.size();++stem)
                if(mixerGains[stem]!=0.0f)mixed+=mixerGains[stem]*interpolate(state.stems[stem]->audio);
            return mixed;
        };
        const float panL = std::sqrt(0.5f * (1 - p.pan)), panR = std::sqrt(0.5f * (1 + p.pan));
        const double velocityCutoff = p.cutoff * (0.25 + 0.75 * v.velocity);
        const float f = static_cast<float>(std::tan(juce::MathConstants<double>::pi * juce::jlimit(20.0, sampleRate * 0.45, velocityCutoff) / sampleRate));
        const float damping = 1.0f / juce::jlimit(0.1f, 2.0f, p.resonance);
        const float filterScale = 1.0f / (1.0f + damping * f + f * f);
        const int bus = juce::jlimit(0, getBusCount(false) - 1, p.output);
        const int target = getBus(false, bus)->isEnabled() ? getChannelIndexInProcessBlockBuffer(false, bus, 0) : 0;
        float voicePeak = 0.0f;
        for (int i = start; i < start + count; ++i)
        {
            if ((!stretching && (v.position < p.start || v.position >= p.end)) || (stretching && v.elapsed >= v.duration) || v.releaseGain <= 0)
            { v.source = nullptr; break; }
            if (v.releasing)
            {
                const double fadeSamples = v.monoChoked ? std::max(1.0, sampleRate * 0.002) : releaseSamples;
                v.releaseGain -= static_cast<float>(1.0 / fadeSamples);
            }
            const double remaining = stretching ? v.duration - v.elapsed : (p.reverse ? v.position - p.start + 1 : p.end - v.position) / v.step;
            const float env = static_cast<float>(std::min({1.0, (v.elapsed + 1) / attackSamples, remaining / releaseSamples})) * std::max(0.0f, v.releaseGain);
            auto sample = [&](int ch) {
                if (!stretching) return read(ch, v.position);
                // Overlapped short grains decouple duration from pitch.
                const double grain = 0.04 * sampleRate, hop = grain * 0.5, phase = std::fmod(v.elapsed, hop);
                const double base = v.elapsed - phase;
                const double ratio = static_cast<double>(p.end - p.start) / v.duration;
                auto at = [&](double anchor, double offset) { const double pos = anchor * ratio + offset * v.step; return read(ch, p.reverse ? p.end - 1 - pos : p.start + pos); };
                const float blend = static_cast<float>(0.5 - 0.5 * std::cos(juce::MathConstants<double>::pi * phase / hop));
                return at(base, phase) * blend + at(base - hop, phase + hop) * (1 - blend);
            };
            float l = sample(0), r = sample(1);
            if (p.drive > 0) { const float d = 1 + p.drive * 8; l = std::tanh(l * d) / std::tanh(d); r = std::tanh(r * d) / std::tanh(d); }
            if (p.filter != 0)
            {
                auto filterSample = [&](float input, float& lowState, float& bandState) {
                    const float high = (input - (damping + f) * bandState - lowState) * filterScale;
                    const float band = f * high + bandState;
                    const float low = f * band + lowState;
                    bandState = f * high + band;
                    lowState = f * band + low;
                    return p.filter == 1 ? low : high;
                };
                l = filterSample(l, v.filterL, v.bandL);
                r = filterSample(r, v.filterR, v.bandR);
            }
            const float gain = env * p.gain * v.velocity * stemGain;
            const float sampleL = l * gain * panL, sampleR = r * gain * panR;
            output.addSample(target, i, sampleL); output.addSample(target + 1, i, sampleR);
            voicePeak = std::max(voicePeak, std::max(std::abs(sampleL), std::abs(sampleR)));
            v.position += p.reverse ? -v.step : v.step; v.elapsed += 1;
        }
        if (p.source >= 1 && p.source <= 4)
        {
            auto& meter = blockStemPeaks[static_cast<size_t>(p.source - 1)];
            meter = std::max(meter, voicePeak);
        }
    }
}
void Processor::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    audio.clear();
    blockStemPeaks.fill(0.0f);
    const State* s=nullptr;
    for(int attempt=0;attempt<4;++attempt)
    {
        s=realtime.load(std::memory_order_seq_cst);hazard.store(s,std::memory_order_seq_cst);
        if(s==realtime.load(std::memory_order_seq_cst))break;
        s=nullptr;
    }
    if (!s || audio.getNumChannels() < 2) { hazard.store(nullptr); return; }
    if (playingGeneration != s->sourceGeneration) { voices = {}; playingGeneration = s->sourceGeneration; }
    if (s->monoPads)
    {
        Voice* latest = nullptr;
        for (auto& v : voices)
            if (v.source && !v.monoChoked && (!latest || v.triggerOrder > latest->triggerOrder)) latest = &v;
        for (auto& v : voices)
            if (v.source && &v != latest) { v.releasing = true; v.monoChoked = true; }
    }
    if (auto* playhead = getPlayHead()) if (auto position = playhead->getPosition()) if (auto bpm = position->getBpm()) hostTempo = juce::jlimit(30.0, 300.0, *bpm);
    if (recordRequested.load() && !recordActive.load()) { recordedCount.store(0); recordClock = 0; recordedTempo.store(hostTempo); recordActive.store(true); }
    else if (!recordRequested.load()) recordActive.store(false);
    auto read = eventRead.load(std::memory_order_relaxed);
    const auto write = eventWrite.load(std::memory_order_acquire);
    while (read != write) { const auto e = events[read % events.size()]; if (e.down) startVoice(*s, e.pad, -1, 1); else stopVoice(-1, e.pad); if (e.pad >= 0 && e.pad < 64) recordNote(s->pads[static_cast<size_t>(e.pad)].note,e.down?127:0,0); ++read; }
    eventRead.store(read, std::memory_order_release);
    int cursor = 0;
    for (const auto metadata : midi)
    {
        const int at = juce::jlimit(cursor, audio.getNumSamples(), metadata.samplePosition);
        render(*s,audio, cursor, at - cursor); cursor = at;
        if(metadata.numBytes<3)continue;
        const int type=metadata.data[0]&0xf0, note=metadata.data[1]&0x7f, velocity=metadata.data[2]&0x7f;
        if (type==0x90 && velocity>0)
        {
            if (learnPad.load() >= 0) { learnedNote.store(note); continue; }
            recordNote(note,velocity,at);
            for (int i = s->bank * 16; i < s->bank * 16 + 16; ++i)
                if (s->pads[static_cast<size_t>(i)].note == note) startVoice(*s,i,note,static_cast<float>(velocity)/127.0f);
        }
        else if (type==0x80 || (type==0x90 && velocity==0)) { stopVoice(note); recordNote(note,0,at); }
        else if (type==0xb0 && (note==120 || note==123)) for (auto& v : voices) v.releasing = true;
    }
    render(*s,audio, cursor, audio.getNumSamples() - cursor);
    for (auto& active : activePads) active.store(false);
    currentSample.store(-1);
    currentSource.store(-1);
    for (auto& v : voices) if (v.source && !v.monoChoked) { activePads[static_cast<size_t>(v.pad)].store(true); currentSample.store(static_cast<int>(v.position)); currentSource.store(v.settings.source); }
    float l = 0.0f, r = 0.0f;
    for (int channel = 0; channel + 1 < audio.getNumChannels(); channel += 2)
    {
        l = std::max(l, audio.getMagnitude(channel, 0, audio.getNumSamples()));
        r = std::max(r, audio.getMagnitude(channel + 1, 0, audio.getNumSamples()));
    }
    leftPeak.store(l); rightPeak.store(r);
    peak.store(std::max(l, r));
    for (size_t i = 0; i < stemPeaks.size(); ++i) stemPeaks[i].store(blockStemPeaks[i]);
    if (recordActive.load()) recordClock += audio.getNumSamples();
    midi.clear(); hazard.store(nullptr, std::memory_order_seq_cst);
}
void Processor::recordNote(int note, int velocity, int offset)
{
    if (!recordActive.load(std::memory_order_relaxed)) return;
    const int count = recordedCount.load(std::memory_order_relaxed);
    if (count >= static_cast<int>(recordedNotes.size())) return;
    recordedNotes[static_cast<size_t>(count)] = {note, velocity, (recordClock + offset) / sampleRate};
    recordedCount.store(count + 1, std::memory_order_release);
}
juce::File Processor::exportMidi() const
{
    if (recordRequested.load() || recordActive.load()) return {};
    const int count = recordedCount.load(std::memory_order_acquire);
    if (count == 0) return {};
    juce::MidiMessageSequence track;
    const auto tempo = recordedTempo.load();
    track.addEvent(juce::MidiMessage::tempoMetaEvent(static_cast<int>(60000000.0 / tempo)));
    for (int i = 0; i < count; ++i)
    {
        const auto& n = recordedNotes[static_cast<size_t>(i)];
        auto event = n.velocity > 0 ? juce::MidiMessage::noteOn(1,n.note,static_cast<juce::uint8>(n.velocity)) : juce::MidiMessage::noteOff(1,n.note);
        event.setTimeStamp(n.seconds * tempo * 960.0 / 60.0); track.addEvent(event);
    }
    track.updateMatchedPairs();
    juce::MidiFile midi; midi.setTicksPerQuarterNote(960); midi.addTrack(track);
    auto file=juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("Chop-Performance", ".mid");
    if (auto stream=file.createOutputStream()) if (midi.writeTo(*stream)) return file;
    return {};
}
juce::File Processor::exportPad(int pad) const
{
    const auto s = snapshot();
    if (!s->source || pad < 0 || pad >= 64) return {};
    const auto& p = s->pads[static_cast<size_t>(pad)];
    const auto* source=s->audioFor(p.source);
    if (!source || p.end <= p.start) return {};
    auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("Chop-" + juce::String(pad + 1), ".wav");
    juce::WavAudioFormat format;
    auto stream = file.createOutputStream();
    if (!stream) return {};
    auto writer = std::unique_ptr<juce::AudioFormatWriter>(format.createWriterFor(stream.get(), source->sampleRate, static_cast<unsigned>(source->audio.getNumChannels()), 24, {}, 0));
    if (!writer) return {};
    stream.release();
    if (!writer->writeFromAudioSampleBuffer(source->audio, p.start, p.end - p.start)) return {};
    return file;
}
void Processor::getStateInformation(juce::MemoryBlock& destination)
{
    const auto s = snapshot();
    juce::MemoryOutputStream out(destination, false);
    size_t serializedBytes=16384;
    auto addAudioBytes=[&serializedBytes](const std::shared_ptr<const AudioSource>& audio){
        if(audio)serializedBytes+=static_cast<size_t>(audio->audio.getNumChannels())*static_cast<size_t>(audio->audio.getNumSamples())*sizeof(float);
    };
    addAudioBytes(s->source);
    for(const auto& stem:s->stems)addAudioBytes(stem);
    out.preallocate(serializedBytes);
    out.writeInt(0x43535431); out.writeInt(4); out.writeInt(s->bank); out.writeInt(s->count); out.writeDouble(s->bpm);
    out.writeFloat(s->sensitivity); out.writeBool(s->snap); out.writeBool(s->fullLevel); out.writeBool(s->sync); out.writeInt(static_cast<int>(s->mode));
    out.writeBool(s->monoPads);
    for (const auto& p : s->pads)
    {
        for (int x : {p.start,p.end,p.note,p.choke,p.output,p.filter,p.source}) out.writeInt(x);
        for (float x : {p.pitch,p.fine,p.stretch,p.gain,p.pan,p.drive,p.cutoff,p.resonance,p.attack,p.release}) out.writeFloat(x);
        out.writeBool(p.reverse); out.writeBool(p.gate);
    }
    auto writeAudio=[&out](const std::shared_ptr<const AudioSource>& source)
    {
        out.writeBool(static_cast<bool>(source));
        if (!source) return;
        const auto& a = *source;
        out.writeString(a.name); out.writeDouble(a.sampleRate); out.writeDouble(a.bpm); out.writeInt(a.downbeat); out.writeString(a.key);
        out.writeInt(a.audio.getNumChannels()); out.writeInt(a.audio.getNumSamples());
        for (int ch = 0; ch < a.audio.getNumChannels(); ++ch) out.write(a.audio.getReadPointer(ch), static_cast<size_t>(a.audio.getNumSamples()) * sizeof(float));
    };
    writeAudio(s->source);
    out.writeInt(s->focus);
    out.writeInt(s->stemOffset);
    for (int i=0;i<4;++i)
    {
        const auto index=static_cast<size_t>(i);
        out.writeFloat(s->stemVolume[index]);out.writeBool(s->stemMute[index]);out.writeBool(s->stemSolo[index]);
        writeAudio(s->stems[index]);
    }
}
void Processor::setStateInformation(const void* data, int size)
{
    if (size < 32) return;
    juce::MemoryInputStream in(data, static_cast<size_t>(size), false);
    if (in.readInt() != 0x43535431) return;
    const int version=in.readInt(); if(version<1 || version>4)return;
    auto s = std::make_shared<State>();
    s->bank = juce::jlimit(0,3,in.readInt()); s->count = juce::jlimit(1,64,in.readInt()); s->bpm = juce::jlimit(30.0,300.0,in.readDouble());
    s->sensitivity = juce::jlimit(0.0f,1.0f,in.readFloat()); s->snap = in.readBool(); s->fullLevel = in.readBool(); s->sync = in.readBool(); s->mode = static_cast<ChopMode>(juce::jlimit(0,version>=3?3:2,in.readInt()));
    if (version >= 4) { if (in.getNumBytesRemaining() < 1) return; s->monoPads = in.readBool(); }
    if (!std::isfinite(s->bpm) || !std::isfinite(s->sensitivity)) return;
    for (auto& p : s->pads)
    {
        if (in.getNumBytesRemaining() < (version>=2?70:66)) return;
        p.start=in.readInt(); p.end=in.readInt(); p.note=juce::jlimit(0,127,in.readInt()); p.choke=juce::jlimit(0,4,in.readInt()); p.output=in.readInt(); p.filter=juce::jlimit(0,2,in.readInt());
        if(version>=2)p.source=juce::jlimit(0,4,in.readInt());
        float* parameters[] = {&p.pitch,&p.fine,&p.stretch,&p.gain,&p.pan,&p.drive,&p.cutoff,&p.resonance,&p.attack,&p.release};
        for (auto* value : parameters) { *value = in.readFloat(); if (!std::isfinite(*value)) return; }
        p.reverse=in.readBool(); p.gate=in.readBool();
        p.pitch=juce::jlimit(-12.f,12.f,p.pitch); p.fine=juce::jlimit(-100.f,100.f,p.fine); p.stretch=juce::jlimit(0.5f,2.f,p.stretch); p.gain=juce::jlimit(0.f,2.f,p.gain); p.pan=juce::jlimit(-1.f,1.f,p.pan); p.attack=juce::jlimit(0.002f,1.f,p.attack); p.release=juce::jlimit(0.002f,1.f,p.release);
        p.cutoff=juce::jlimit(20.f,20000.f,p.cutoff);p.drive=juce::jlimit(0.f,1.f,p.drive);p.resonance=juce::jlimit(0.1f,2.f,p.resonance);p.output=juce::jlimit(0,7,p.output);
    }
    auto readAudio=[&in](std::shared_ptr<const AudioSource>& destination)
    {
        if(in.getNumBytesRemaining()<1)return false;
        if(!in.readBool())return true;
        auto a = std::make_shared<AudioSource>();
        a->name=in.readString(); a->sampleRate=in.readDouble(); a->bpm=in.readDouble(); a->downbeat=in.readInt(); a->key=in.readString();
        const int channels=in.readInt(), samples=in.readInt();
        if (channels < 1 || channels > 2 || samples < 2 || samples > 48000000 || !std::isfinite(a->sampleRate) || a->sampleRate < 8000 || a->sampleRate > 384000 || in.getNumBytesRemaining() < static_cast<int64_t>(channels) * samples * 4) return false;
        a->audio.setSize(channels,samples);
        for (int ch=0;ch<channels;++ch) if (in.read(a->audio.getWritePointer(ch), samples*4) != samples*4) return false;
        const auto savedBpm=a->bpm; const auto savedKey=a->key; const int savedDownbeat=a->downbeat;
        analyse(*a); a->bpm=savedBpm; a->key=savedKey; a->downbeat=savedDownbeat;
        destination=a;return true;
    };
    if(!readAudio(s->source))return;
    if(version>=2)
    {
        if(in.getNumBytesRemaining()<4)return;
        s->focus=juce::jlimit(0,4,in.readInt());
        if (version >= 3)
        {
            if (in.getNumBytesRemaining() < 4) return;
            s->stemOffset = in.readInt();
            if (s->stemOffset < 0 || (s->source && s->stemOffset >= s->source->audio.getNumSamples())) return;
        }
        for(int stem=0;stem<4;++stem)
        {
            const auto index=static_cast<size_t>(stem);
            if(in.getNumBytesRemaining()<7)return;
            s->stemVolume[index]=juce::jlimit(0.f,2.f,in.readFloat());
            if(!std::isfinite(s->stemVolume[index]))return;
            s->stemMute[index]=in.readBool();s->stemSolo[index]=in.readBool();
            if(!readAudio(s->stems[index]))return;
            if(s->stems[index])
            {
                if (!s->source || s->stems[index]->sampleRate != s->source->sampleRate) return;
                const int stemLength = s->stems[index]->audio.getNumSamples();
                if (version < 3 && stemLength != s->source->audio.getNumSamples()) return;
                if (stemLength > s->source->audio.getNumSamples() - s->stemOffset) return;
                if (index > 0 && s->stems[0] && stemLength != s->stems[0]->audio.getNumSamples()) return;
            }
        }
    }
    if(in.getNumBytesRemaining()!=0)return;
    if(!s->focusedAudio())s->focus=0;
    for(auto& p:s->pads)
    {
        const auto* source=s->audioFor(p.source);
        if(!source){p.start=p.end=0;p.source=0;continue;}
        const int samples=source->audio.getNumSamples();
        p.start=juce::jlimit(0,samples,p.start);p.end=juce::jlimit(p.start,samples,p.end);
    }
    ++importGeneration; busy.store(false); cancelSeparation();
    std::lock_guard<std::mutex> lock(stateMutex); s->sourceGeneration=current->sourceGeneration+1; publish(std::move(s));
}
juce::AudioProcessorEditor* Processor::createEditor() { return new Editor(*this); }
}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new chop::Processor(); }
