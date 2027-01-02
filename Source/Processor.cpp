#include "Processor.h"
#include "Editor.h"
#include "Mp3Import.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace chop
{
namespace
{
constexpr float maxSafeAudioMagnitude = 1.0e12f;
// 26 bits address all supported source frames, three bits encode source + 1,
// and the remaining bits encode transport action or the published play flag.
constexpr uint32_t previewFrameMask = (1u << 26) - 1u;
constexpr uint32_t previewSourceShift = 26;
constexpr uint32_t previewPlayAction = 1u << 29;
constexpr uint32_t previewPauseAction = 2u << 29;
constexpr uint32_t previewStopAction = 3u << 29;
constexpr uint32_t previewActionMask = 7u << 29;
static_assert(Processor::maxAudioFrames <= previewFrameMask, "Preview frame encoding must cover the full source");
bool validAudioSample(float sample)
{
    // Analysis accumulates powers in floats. Leave headroom even for very long files.
    // Ordinary floating-point audio (including overs above unity) is untouched.
    return std::isfinite(sample) && std::abs(sample) <= maxSafeAudioMagnitude;
}
bool validSourceFormat(double sampleRate, int channels, int frames)
{
    return std::isfinite(sampleRate) && sampleRate >= 8000.0 && sampleRate <= 384000.0
        && channels >= 1 && channels <= 2 && frames >= 2 && frames <= Processor::maxAudioFrames;
}
}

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
void Processor::prepareToPlay(double rate, int)
{
    sampleRate = rate;
    voices = {};
    previewRequest.store(0);
    resetPreviewPlayback();
    publishPreviewStatus();
}
void Processor::releaseResources()
{
    voices = {};
    previewRequest.store(0);
    resetPreviewPlayback();
    publishPreviewStatus();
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
    // Preserve the current snapshot if growing the retirement list fails.
    retired.push_back(current);
    const bool replacedAudio = next->source != current->source || next->stems != current->stems;
    // All audio identities must advance the source generation, including callers
    // of update() that directly replace a source buffer.
    if (replacedAudio && next->sourceGeneration == current->sourceGeneration)
        ++next->sourceGeneration;
    if (next->sourceGeneration != current->sourceGeneration || next->focus != current->focus)
        stopPreview();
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
    uint64_t generation;
    {
        std::lock_guard<std::mutex> stateLock(stateMutex);
        std::lock_guard<std::mutex> statusLock(statusMutex);
        generation = ++importGeneration;
        invalidateSeparation();
        busy.store(true);
        stopPreview();
    }
    auto finishImport = [this, generation](const char* message, const juce::String& detail = {}) {
        std::lock_guard<std::mutex> lock(statusMutex);
        if (generation != importGeneration.load()) return;
        busy.store(false);
        try { status = message + detail; }
        catch (...) { /* Busy is already cleared, even under memory pressure. */ }
    };
    try
    {
        {
            std::lock_guard<std::mutex> lock(statusMutex);
            if (generation != importGeneration.load()) return;
            status = "Analysing " + file.getFileName();
        }
        workers.addJob([this, file, generation, finishImport] {
            try
            {
                if (generation != importGeneration.load()) return;
                auto source = std::make_shared<AudioSource>();
                source->name = file.getFileName();
                if (file.hasFileExtension("mp3"))
                {
                    const auto error = decodeMp3(file, *source, maxAudioFrames);
                    if (error.isNotEmpty()) { finishImport("Import failed: ", error); return; }
                }
                else
                {
                    juce::AudioFormatManager formats;
                    formats.registerBasicFormats();
                    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
                    if (!reader || reader->lengthInSamples < 2 || reader->lengthInSamples > maxAudioFrames
                        || !validSourceFormat(reader->sampleRate, static_cast<int>(std::min(2u, reader->numChannels)),
                                              static_cast<int>(reader->lengthInSamples)))
                    { finishImport("Import failed: unsupported or oversized audio file"); return; }
                    source->sampleRate = reader->sampleRate;
                    source->audio.setSize(static_cast<int>(std::min(2u, reader->numChannels)), static_cast<int>(reader->lengthInSamples));
                    if (!reader->read(&source->audio, 0, source->audio.getNumSamples(), 0, true, true))
                    { finishImport("Import failed: audio decoding failed"); return; }
                }
                if (!validSourceFormat(source->sampleRate, source->audio.getNumChannels(), source->audio.getNumSamples()))
                { finishImport("Import failed: unsupported audio format"); return; }
                for (int ch = 0; ch < source->audio.getNumChannels(); ++ch)
                    if (!std::all_of(source->audio.getReadPointer(ch), source->audio.getReadPointer(ch) + source->audio.getNumSamples(), validAudioSample))
                    { finishImport("Import failed: invalid audio samples"); return; }
                analyse(*source);
                {
                    std::lock_guard<std::mutex> lock(stateMutex);
                    if (generation != importGeneration.load()) return;
                    auto next = std::make_shared<State>(*current);
                    next->source = source; next->stems = {}; next->focus = 0; next->stemOffset = 0; next->stemMute = {}; next->stemSolo = {}; next->stemVolume = {1,1,1,1}; ++next->sourceGeneration;
                    next->bpm = source->bpm; next->mode = ChopMode::smart; next->count = 16; next->bank = 0;
                    assignSlices(*next); publish(std::move(next));
                }
                finishImport("Ready - ", source->name);
            }
            catch (const std::bad_alloc&) { finishImport("Import failed: insufficient memory"); }
            catch (...) { finishImport("Import failed: unexpected decoding or analysis error"); }
        });
    }
    catch (const std::bad_alloc&) { finishImport("Import failed: insufficient memory"); }
    catch (...) { finishImport("Import failed: could not start background job"); }
}
void Processor::cancelSeparation()
{
    std::lock_guard<std::mutex> stateLock(stateMutex);
    std::lock_guard<std::mutex> statusLock(statusMutex);
    invalidateSeparation();
}
void Processor::invalidateSeparation()
{
    ++separationGeneration;
    separating.store(false);
    stemProgress.store(0);
}
void Processor::separateStems(const juce::File& model, int requestedFocus) { startStemJob(model, false, requestedFocus); }
void Processor::generateBeatKit(const juce::File& model) { startStemJob(model, true); }
void Processor::startStemJob(const juce::File& model, bool makeKit, int requestedFocus)
{
    std::shared_ptr<const State> previous;
    uint64_t generation;
    {
        std::lock_guard<std::mutex> stateLock(stateMutex);
        std::lock_guard<std::mutex> statusLock(statusMutex);
        if (!current->source || busy.load() || separating.load()) return;
        previous = current;
        generation = ++separationGeneration;
        separating.store(true);
        stemProgress.store(0);
    }
    auto finish = [this,generation](const char* message, const juce::String& detail = {}, bool completed = false) {
        std::lock_guard<std::mutex> lock(statusMutex);
        if (separationGeneration.load()!=generation) return;
        separating.store(false);
        if (completed) stemProgress.store(1);
        try { status = message + detail; } catch (...) {}
    };
    try
    {
        {
            std::lock_guard<std::mutex> lock(statusMutex);
            if (separationGeneration.load()!=generation) return;
            status = "Separating the entire recording";
        }
        workers.addJob([this, previous, model, generation, makeKit, requestedFocus, finish] {
        auto report = [this,generation](float progress) {
            std::lock_guard<std::mutex> lock(statusMutex);
            if (separationGeneration.load()!=generation) return false;
            stemProgress.store(progress); return true;
        };
        try
        {
            if (separationGeneration.load()!=generation) return;
            const bool reuse = makeKit && previous->hasFullStems();
            auto stems = reuse ? previous->stems : separateAudio(*previous->source, model, report);
            if (separationGeneration.load()!=generation) return;
            if (!std::all_of(stems.begin(), stems.end(), [](const auto& stem){ return static_cast<bool>(stem); }))
            { finish("Stem separation failed: incomplete result"); return; }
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
                if (separationGeneration.load()!=generation) return;
                if (current->source!=previous->source) { finish("Stem separation cancelled: source changed"); return; }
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
            if (makeKit) finish("Beat kit ready - ", juce::String(kitCount) + " samples", true);
            else finish("Four full-length stems ready", {}, true);
        }
        catch (const std::bad_alloc&) { finish("Stem separation failed: insufficient memory"); }
        catch (const std::exception& error)
        {
            try { finish("Stem separation failed: ", juce::String(error.what())); }
            catch (...) { finish("Stem separation failed: unexpected error"); }
        }
        catch (...) { finish("Stem separation failed: unexpected error"); }
        });
    }
    catch (const std::bad_alloc&) { finish("Stem separation failed: insufficient memory"); }
    catch (...) { finish("Stem separation failed: could not start background job"); }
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
    if (pad < 0 || pad >= 64) return;
    const auto write = eventWrite.load(std::memory_order_relaxed);
    if (write - eventRead.load(std::memory_order_acquire) >= events.size())
    {
        if (!down) pendingUiReleases[static_cast<size_t>(pad)].store(write + 1, std::memory_order_release);
        return;
    }
    events[write % events.size()] = {pad, down}; eventWrite.store(write + 1, std::memory_order_release);
}
void Processor::playPreview(int source, int startSample)
{
    // Pair the request with the generation of the source selected by the UI.
    // This lock is used only on the requesting thread, never the audio thread.
    std::lock_guard<std::mutex> lock(stateMutex);
    const auto* audio = current->audioFor(source);
    if (busy.load() || !audio || !validSourceFormat(audio->sampleRate, audio->audio.getNumChannels(), audio->audio.getNumSamples()))
    {
        stopPreview();
        return;
    }
    const uint32_t frame = static_cast<uint32_t>(juce::jlimit(0, audio->audio.getNumSamples() - 1, startSample));
    const uint32_t sourceCode = static_cast<uint32_t>(source + 1) << previewSourceShift;
    previewRequest.store((current->sourceGeneration << 32) | previewPlayAction | sourceCode | frame, std::memory_order_release);
}
void Processor::pausePreview()
{
    previewRequest.store(previewPauseAction, std::memory_order_release);
}
void Processor::stopPreview()
{
    previewRequest.store(previewStopAction, std::memory_order_release);
}
bool Processor::previewPlaying() const
{
    return (previewStatus.load(std::memory_order_acquire) & previewPlayAction) != 0;
}
int Processor::previewSample() const
{
    const auto encodedStatus = previewStatus.load(std::memory_order_acquire);
    return encodedStatus == 0 ? -1 : static_cast<int>(encodedStatus & previewFrameMask);
}
int Processor::previewSource() const
{
    const auto encodedStatus = previewStatus.load(std::memory_order_acquire);
    return static_cast<int>((encodedStatus >> previewSourceShift) & 7u) - 1;
}
void Processor::resetPreviewPlayback()
{
    previewAudio = nullptr;
    previewSourceId = -1;
    previewPosition = 0.0;
    previewActive = false;
}
void Processor::publishPreviewStatus()
{
    const uint32_t encodedStatus = previewSourceId < 0 ? 0u
        : (static_cast<uint32_t>(previewSourceId + 1) << previewSourceShift)
            | static_cast<uint32_t>(previewPosition) | (previewActive ? previewPlayAction : 0u);
    previewStatus.store(encodedStatus, std::memory_order_release);
}
void Processor::applyPreviewRequest(const State& state)
{
    auto request = previewRequest.load(std::memory_order_acquire);
    if (request == 0) return;
    const auto action = static_cast<uint32_t>(request) & previewActionMask;
    const bool generationMatches = static_cast<uint32_t>(request >> 32) == static_cast<uint32_t>(state.sourceGeneration);
    if (action == previewPlayAction && !generationMatches && realtime.load(std::memory_order_seq_cst) != &state)
        return; // This callback may still have the preceding snapshot. Retry next block.
    if (!previewRequest.compare_exchange_strong(request, 0, std::memory_order_acq_rel))
        return; // A newer request superseded this one.

    if (action == previewPauseAction)
    {
        previewActive = false;
        return;
    }
    resetPreviewPlayback();
    if (action != previewPlayAction || !generationMatches) return;

    const int source = static_cast<int>((request >> previewSourceShift) & 7u) - 1;
    const auto* audio = state.audioFor(source);
    if (!audio || !validSourceFormat(audio->sampleRate, audio->audio.getNumChannels(), audio->audio.getNumSamples()))
        return;
    previewAudio = audio;
    previewSourceId = source;
    previewPosition = juce::jlimit(0, audio->audio.getNumSamples() - 1, static_cast<int>(request & previewFrameMask));
    previewActive = true;
    // Audition and pad performance are exclusive so playback never sums with
    // already sounding chops or consumes an additional sampler voice.
    voices = {};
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
    resetPreviewPlayback();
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
void Processor::renderPreview(const State& state, juce::AudioBuffer<float>& output, int start, int count)
{
    if (!previewActive) return;
    // Resolve from the current snapshot. Never dereference an identity retained
    // from a preceding callback; that snapshot may already have been reclaimed.
    const auto* source = state.audioFor(previewSourceId);
    if (!source || source != previewAudio || !std::isfinite(sampleRate) || sampleRate <= 0.0)
    { resetPreviewPlayback(); return; }

    const auto& audio = source->audio;
    const int length = audio.getNumSamples();
    const auto* left = audio.getReadPointer(0);
    const auto* right = audio.getReadPointer(audio.getNumChannels() - 1);
    const double step = source->sampleRate / sampleRate;
    if (!std::isfinite(step) || step <= 0.0) { resetPreviewPlayback(); return; }
    const int sourceId = previewSourceId;
    float previewPeak = 0.0f;
    auto* destinationL = output.getWritePointer(0, start);
    auto* destinationR = output.getWritePointer(1, start);
    for (int i = 0; i < count && previewPosition < length; ++i)
    {
        const int index = static_cast<int>(previewPosition);
        const int next = std::min(index + 1, length - 1);
        const float fraction = static_cast<float>(previewPosition - index);
        const float l = left[index] * (1.0f - fraction) + left[next] * fraction;
        const float r = right[index] * (1.0f - fraction) + right[next] * fraction;
        destinationL[i] += l;
        destinationR[i] += r;
        previewPeak = std::max(previewPeak, std::max(std::abs(l), std::abs(r)));
        previewPosition += step;
    }
    if (sourceId > 0)
    {
        auto& meter = blockStemPeaks[static_cast<size_t>(sourceId - 1)];
        meter = std::max(meter, previewPeak);
    }
    if (previewPosition >= length) resetPreviewPlayback();
}
void Processor::render(const State& state, juce::AudioBuffer<float>& output, int start, int count)
{
    if (count <= 0) return;
    renderPreview(state, output, start, count);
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
        const double grain = 0.04 * sampleRate, hop = grain * 0.5;
        const double stretchRatio = stretching ? static_cast<double>(p.end - p.start) / v.duration : 0.0;
        const bool driveEnabled = p.drive > 0;
        const float driveAmount = 1 + p.drive * 8;
        const float driveNorm = driveEnabled ? std::tanh(driveAmount) : 1.0f;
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
        float f = 0.0f, damping = 0.0f, filterScale = 0.0f;
        if (p.filter != 0)
        {
            const double velocityCutoff = p.cutoff * (0.25 + 0.75 * v.velocity);
            f = static_cast<float>(std::tan(juce::MathConstants<double>::pi * juce::jlimit(20.0, sampleRate * 0.45, velocityCutoff) / sampleRate));
            damping = 1.0f / juce::jlimit(0.1f, 2.0f, p.resonance);
            filterScale = 1.0f / (1.0f + damping * f + f * f);
        }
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
            float l, r;
            if (stretching)
            {
                // Both channels use the same overlapping grain positions and window.
                const double phase = std::fmod(v.elapsed, hop);
                const double base = v.elapsed - phase;
                const double posA = base * stretchRatio + phase * v.step;
                const double posB = (base - hop) * stretchRatio + (phase + hop) * v.step;
                const double readA = p.reverse ? p.end - 1 - posA : p.start + posA;
                const double readB = p.reverse ? p.end - 1 - posB : p.start + posB;
                const float blend = static_cast<float>(0.5 - 0.5 * std::cos(juce::MathConstants<double>::pi * phase / hop));
                l = read(0, readA) * blend + read(0, readB) * (1 - blend);
                r = read(1, readA) * blend + read(1, readB) * (1 - blend);
            }
            else
            {
                l = read(0, v.position);
                r = read(1, v.position);
            }
            if (driveEnabled) { l = std::tanh(l * driveAmount) / driveNorm; r = std::tanh(r * driveAmount) / driveNorm; }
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
    if (playingGeneration != s->sourceGeneration)
    {
        voices = {};
        resetPreviewPlayback();
        playingGeneration = s->sourceGeneration;
    }
    if (previewAudio && s->audioFor(previewSourceId) != previewAudio) resetPreviewPlayback();
    applyPreviewRequest(*s);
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
    auto reconcileRelease = [&](int pad) {
        auto& pending = pendingUiReleases[static_cast<size_t>(pad)];
        auto release = pending.load(std::memory_order_acquire);
        if (release != 0 && release - 1 <= read
            && pending.compare_exchange_strong(release, 0, std::memory_order_acq_rel))
        {
            stopVoice(-1, pad);
            recordNote(s->pads[static_cast<size_t>(pad)].note, 0, 0);
        }
    };
    while (read != write)
    {
        const auto e = events[read % events.size()];
        reconcileRelease(e.pad);
        if (e.down) startVoice(*s, e.pad, -1, 1); else stopVoice(-1, e.pad);
        recordNote(s->pads[static_cast<size_t>(e.pad)].note,e.down?127:0,0);
        ++read;
    }
    for (int pad = 0; pad < 64; ++pad) reconcileRelease(pad);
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
        else if (type==0xb0 && (note==120 || note==123))
        {
            resetPreviewPlayback();
            for (auto& v : voices) v.releasing = true;
        }
    }
    render(*s,audio, cursor, audio.getNumSamples() - cursor);
    publishPreviewStatus();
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
    destination.reset();
    try
    {
        const auto s = snapshot();
        // Exact allocation avoids a large reallocation/shrink and lets a failed
        // write leave the caller with empty (rather than partially valid) data.
        size_t serializedBytes = 36 + s->pads.size() * 70 + 8 + s->stems.size() * 6;
        auto addAudioBytes = [&serializedBytes](const std::shared_ptr<const AudioSource>& audio)
        {
            ++serializedBytes;
            if (audio)
                serializedBytes += 26 + audio->name.getNumBytesAsUTF8() + audio->key.getNumBytesAsUTF8()
                    + 4 + static_cast<size_t>(audio->audio.getNumChannels()) * static_cast<size_t>(audio->audio.getNumSamples()) * sizeof(float);
        };
        addAudioBytes(s->source);
        for (const auto& stem : s->stems) addAudioBytes(stem);
        if (serializedBytes > static_cast<size_t>(maxSerializedStateBytes)) return;
        destination.setSize(serializedBytes);
        juce::MemoryOutputStream out(destination.getData(), destination.getSize());
        out.writeInt(0x43535431); out.writeInt(4); out.writeInt(s->bank); out.writeInt(s->count); out.writeDouble(s->bpm);
        out.writeFloat(s->sensitivity); out.writeBool(s->snap); out.writeBool(s->fullLevel); out.writeBool(s->sync); out.writeInt(static_cast<int>(s->mode));
        out.writeBool(s->monoPads);
        for (const auto& p : s->pads)
        {
            for (int x : {p.start,p.end,p.note,p.choke,p.output,p.filter,p.source}) out.writeInt(x);
            for (float x : {p.pitch,p.fine,p.stretch,p.gain,p.pan,p.drive,p.cutoff,p.resonance,p.attack,p.release}) out.writeFloat(x);
            out.writeBool(p.reverse); out.writeBool(p.gate);
        }
        auto writeAudio = [&out](const std::shared_ptr<const AudioSource>& source)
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
        for (int i = 0; i < 4; ++i)
        {
            const auto index = static_cast<size_t>(i);
            out.writeFloat(s->stemVolume[index]); out.writeBool(s->stemMute[index]); out.writeBool(s->stemSolo[index]);
            writeAudio(s->stems[index]);
        }
        if (out.getDataSize() != serializedBytes) destination.reset();
    }
    catch (...) { destination.reset(); }
}
void Processor::setStateInformation(const void* data, int size)
{
    restoreState(data, size);
}
bool Processor::restoreState(const void* data, int size)
{
    auto fail = [this](const char* detail)
    {
        std::lock_guard<std::mutex> lock(statusMutex);
        try { status = "Preset restore failed: " + juce::String(detail); } catch (...) {}
        return false;
    };
    try
    {
        if (!data || size < 35 || size > maxSerializedStateBytes) return fail("invalid state size");
        juce::MemoryInputStream in(data, static_cast<size_t>(size), false);
        if (in.readInt() != 0x43535431) return fail("unrecognized state");
        const int version = in.readInt();
        if (version < 1 || version > 4) return fail("unsupported state version");
        if (in.getNumBytesRemaining() < (version >= 4 ? 28 : 27)) return fail("truncated header");
        auto s = std::make_shared<State>();
        s->bank = juce::jlimit(0,3,in.readInt()); s->count = juce::jlimit(1,64,in.readInt());
        const auto bpm = in.readDouble();
        const auto sensitivity = in.readFloat();
        if (!std::isfinite(bpm) || !std::isfinite(sensitivity)) return fail("invalid sampler parameters");
        s->bpm = juce::jlimit(30.0,300.0,bpm); s->sensitivity = juce::jlimit(0.0f,1.0f,sensitivity);
        s->snap = in.readBool(); s->fullLevel = in.readBool(); s->sync = in.readBool(); s->mode = static_cast<ChopMode>(juce::jlimit(0,version>=3?3:2,in.readInt()));
        if (version >= 4) s->monoPads = in.readBool();
        for (auto& p : s->pads)
        {
            if (in.getNumBytesRemaining() < (version>=2?70:66)) return fail("truncated pad parameters");
            p.start=in.readInt(); p.end=in.readInt(); p.note=juce::jlimit(0,127,in.readInt()); p.choke=juce::jlimit(0,4,in.readInt()); p.output=in.readInt(); p.filter=juce::jlimit(0,2,in.readInt());
            if(version>=2)p.source=juce::jlimit(0,4,in.readInt());
            float* parameters[] = {&p.pitch,&p.fine,&p.stretch,&p.gain,&p.pan,&p.drive,&p.cutoff,&p.resonance,&p.attack,&p.release};
            for (auto* value : parameters) { *value = in.readFloat(); if (!std::isfinite(*value)) return fail("invalid pad parameters"); }
            p.reverse=in.readBool(); p.gate=in.readBool();
            p.pitch=juce::jlimit(-12.f,12.f,p.pitch); p.fine=juce::jlimit(-100.f,100.f,p.fine); p.stretch=juce::jlimit(0.5f,2.f,p.stretch); p.gain=juce::jlimit(0.f,2.f,p.gain); p.pan=juce::jlimit(-1.f,1.f,p.pan); p.attack=juce::jlimit(0.002f,1.f,p.attack); p.release=juce::jlimit(0.002f,1.f,p.release);
            p.cutoff=juce::jlimit(20.f,20000.f,p.cutoff);p.drive=juce::jlimit(0.f,1.f,p.drive);p.resonance=juce::jlimit(0.1f,2.f,p.resonance);p.output=juce::jlimit(0,7,p.output);
        }

        // Check the entire payload layout and its audio metadata before allocating
        // any sample buffers. A truncated late stem must not allocate earlier stems.
        struct AudioPayload
        {
            std::shared_ptr<AudioSource> audio;
            int channels = 0, samples = 0;
            const char* bytes = nullptr;
        };
        std::array<AudioPayload, 5> payloads;
        auto readString = [&in, data](juce::String& result)
        {
            constexpr int maxStringBytes = 65536;
            const auto* start = static_cast<const char*>(data) + in.getPosition();
            const auto bound = static_cast<size_t>(std::min<juce::int64>(maxStringBytes, in.getNumBytesRemaining()));
            const auto* end = static_cast<const char*>(std::memchr(start, 0, bound));
            if (!end) return false;
            const int length = static_cast<int>(end - start);
            if (!juce::CharPointer_UTF8::isValidString(start, length + 1)) return false;
            result = juce::String::fromUTF8(start, length);
            return in.setPosition(in.getPosition() + length + 1);
        };
        auto readAudio = [&in, &readString, data](AudioPayload& payload)
        {
            if (in.getNumBytesRemaining() < 1) return false;
            if (!in.readBool()) return true;
            auto a = std::make_shared<AudioSource>();
            if (!readString(a->name) || in.getNumBytesRemaining() < 20) return false;
            a->sampleRate = in.readDouble(); a->bpm = in.readDouble(); a->downbeat = in.readInt();
            if (!readString(a->key) || in.getNumBytesRemaining() < 8) return false;
            payload.channels = in.readInt(); payload.samples = in.readInt();
            if (!validSourceFormat(a->sampleRate, payload.channels, payload.samples)
                || !std::isfinite(a->bpm) || a->bpm <= 0.0 || a->bpm > 300.0
                || a->downbeat < 0 || a->downbeat > maxAudioFrames)
                return false;
            const auto bytes = static_cast<juce::int64>(payload.channels) * payload.samples * static_cast<juce::int64>(sizeof(float));
            if (in.getNumBytesRemaining() < bytes) return false;
            payload.bytes = static_cast<const char*>(data) + in.getPosition();
            payload.audio = std::move(a);
            return in.setPosition(in.getPosition() + bytes);
        };
        if (!readAudio(payloads[0])) return fail("invalid source audio");
        if (version >= 2)
        {
            if (in.getNumBytesRemaining() < 4) return fail("truncated mixer state");
            s->focus = juce::jlimit(0,4,in.readInt());
            if (version >= 3)
            {
                if (in.getNumBytesRemaining() < 4) return fail("truncated stem offset");
                s->stemOffset = in.readInt();
                if (s->stemOffset < 0 || (payloads[0].audio && s->stemOffset >= payloads[0].samples))
                    return fail("invalid stem offset");
            }
            int stemLength = 0;
            for (int stem = 0; stem < 4; ++stem)
            {
                const auto index = static_cast<size_t>(stem);
                if (in.getNumBytesRemaining() < 7) return fail("truncated stem state");
                const auto volume = in.readFloat();
                if (!std::isfinite(volume)) return fail("invalid stem gain");
                s->stemVolume[index] = juce::jlimit(0.f,2.f,volume);
                s->stemMute[index] = in.readBool(); s->stemSolo[index] = in.readBool();
                auto& payload = payloads[index + 1];
                if (!readAudio(payload)) return fail("invalid stem audio");
                if (payload.audio)
                {
                    if (!payloads[0].audio || payload.audio->sampleRate != payloads[0].audio->sampleRate
                        || (version < 3 && payload.samples != payloads[0].samples)
                        || payload.samples > payloads[0].samples - s->stemOffset
                        || (stemLength != 0 && payload.samples != stemLength))
                        return fail("unaligned stem audio");
                    stemLength = payload.samples;
                }
            }
        }
        if (in.getNumBytesRemaining() != 0) return fail("unexpected trailing data");
        for (const auto& payload : payloads)
        {
            if (!payload.audio) continue;
            const auto sampleCount = static_cast<size_t>(payload.channels) * payload.samples;
            for (size_t index = 0; index < sampleCount; ++index)
            {
                float sample;
                // Serialized float bytes may be unaligned.
                std::memcpy(&sample, payload.bytes + index * sizeof(float), sizeof(float));
                if (!validAudioSample(sample)) return fail("invalid audio samples");
            }
        }
        for (auto& payload : payloads)
        {
            if (!payload.audio) continue;
            auto& a = *payload.audio;
            a.audio.setSize(payload.channels,payload.samples);
            const auto channelBytes = static_cast<size_t>(payload.samples) * sizeof(float);
            for (int ch = 0; ch < payload.channels; ++ch)
                std::memcpy(a.audio.getWritePointer(ch), payload.bytes + ch * channelBytes, channelBytes);
            const auto savedBpm = a.bpm; const auto savedKey = a.key; const int savedDownbeat = a.downbeat;
            analyse(a); a.bpm = savedBpm; a.key = savedKey; a.downbeat = savedDownbeat;
        }
        s->source = std::move(payloads[0].audio);
        for (size_t i = 0; i < s->stems.size(); ++i) s->stems[i] = std::move(payloads[i + 1].audio);
        if (!s->focusedAudio()) s->focus = 0;
        for (auto& p : s->pads)
        {
            const auto* source = s->audioFor(p.source);
            if (!source) { p.start = p.end = 0; p.source = 0; continue; }
            const int samples = source->audio.getNumSamples();
            p.start = juce::jlimit(0,samples,p.start); p.end = juce::jlimit(p.start,samples,p.end);
        }
        const juce::String restoredStatus = "Preset restored";
        {
            std::lock_guard<std::mutex> stateLock(stateMutex);
            std::lock_guard<std::mutex> statusLock(statusMutex);
            s->sourceGeneration = current->sourceGeneration + 1;
            publish(std::move(s));
            ++importGeneration; busy.store(false); invalidateSeparation();
            status = restoredStatus;
        }
        return true;
    }
    catch (const std::bad_alloc&) { return fail("insufficient memory"); }
    catch (...) { return fail("unexpected state or analysis error"); }
}
juce::AudioProcessorEditor* Processor::createEditor() { return new Editor(*this); }
}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new chop::Processor(); }
