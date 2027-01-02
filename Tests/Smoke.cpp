#include "Processor.h"
#include <chrono>
#include <cmath>
#include <iomanip>
#include <limits>
#include <iostream>
#include <numeric>
#include <stdexcept>

namespace
{
bool check(bool result, const char* description)
{
    std::cout << (result ? "PASS " : "FAIL ") << description << '\n';
    return result;
}

bool finiteAudio(const juce::AudioBuffer<float>& audio)
{
    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        for (int sample = 0; sample < audio.getNumSamples(); ++sample)
            if (!std::isfinite(audio.getSample(channel, sample))) return false;
    return true;
}

// Construct IEEE-float WAV bytes directly so non-finite values reach the decoder.
bool writeFloatWave(const juce::File& file, int rate, int channels, bool malformed)
{
    constexpr int samples = 16384;
    const int dataBytes = channels * samples * 4;
    juce::MemoryOutputStream out;
    out.write("RIFF", 4);
    out.writeInt(36 + dataBytes);
    out.write("WAVEfmt ", 8);
    out.writeInt(16);
    out.writeShort(3);
    out.writeShort(static_cast<short>(channels));
    out.writeInt(rate);
    out.writeInt(rate * channels * 4);
    out.writeShort(static_cast<short>(channels * 4));
    out.writeShort(32);
    out.write("data", 4);
    out.writeInt(dataBytes);
    for (int i = 0; i < samples; ++i)
        for (int channel = 0; channel < channels; ++channel)
        {
            float value = channel == 0 ? 0.25f : -0.125f;
            if (malformed && i == 0) value = std::numeric_limits<float>::quiet_NaN();
            if (malformed && i == 1) value = std::numeric_limits<float>::infinity();
            out.writeFloat(value);
        }
    return file.replaceWithData(out.getData(), out.getDataSize());
}

bool waitForImport(chop::Processor& processor)
{
    for (int i = 0; i < 500 && processor.importing(); ++i)
        juce::Thread::sleep(10);
    return !processor.importing();
}

void configureMatrixPad(chop::Processor& processor, int bus)
{
    processor.update([bus](chop::State& s) {
        s.bank = 0;
        s.focus = 0;
        auto& pad = s.pads[0];
        pad = chop::Pad{};
        pad.start = 0;
        pad.end = s.source->audio.getNumSamples();
        pad.output = bus;
        pad.gate = true;
        pad.release = 0.002f;
    });
}

bool renderMatrixCase(chop::Processor& processor, int sourceChannels, int rate, int blockSize, int bus, int targetChannel)
{
    configureMatrixPad(processor, bus);
    processor.prepareToPlay(rate, std::max(blockSize, 512));
    juce::AudioBuffer<float> audio(processor.getTotalNumOutputChannels(), blockSize);
    juce::MidiBuffer midi;
    const int offset = blockSize / 2;
    midi.addEvent(juce::MidiMessage::noteOn(1, 36, static_cast<juce::uint8>(127)), offset);
    processor.processBlock(audio, midi);

    bool valid = finiteAudio(audio)
        && audio.getSample(targetChannel, offset) > 0.00001f
        && (sourceChannels == 1 ? audio.getSample(targetChannel + 1, offset) > 0.00001f
                                : audio.getSample(targetChannel + 1, offset) < -0.00001f);
    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        for (int i = 0; i < blockSize; ++i)
            if (i < offset || (channel != targetChannel && channel != targetChannel + 1))
                valid = valid && std::abs(audio.getSample(channel, i)) < 1.0e-7f;

    // Vary the next block size, release gate, then verify silence after the fade.
    audio.setSize(processor.getTotalNumOutputChannels(), 512);
    midi.addEvent(juce::MidiMessage::noteOff(1, 36), 0);
    processor.processBlock(audio, midi);
    valid = valid && finiteAudio(audio);
    processor.processBlock(audio, midi);
    valid = valid && finiteAudio(audio) && !processor.padActive(0);
    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        valid = valid && audio.getMagnitude(channel, 0, audio.getNumSamples()) < 1.0e-7f;

    if (!valid)
        std::cout << "Matrix case: source channels=" << sourceChannels << " rate=" << rate
                  << " block=" << blockSize << " pad bus=" << bus << " target=" << targetChannel << '\n';
    processor.releaseResources();
    return valid;
}

bool testRenderMatrix()
{
    constexpr int rates[] = {22050, 44100, 48000, 96000, 192000};
    constexpr int blocks[] = {1, 16, 64, 128, 512, 1024, 2048};
    bool ok = true;
    for (int channels : {1, 2})
    {
        juce::TemporaryFile fixture(".wav");
        const int sourceRate = channels == 1 ? 44100 : 48000;
        if (!check(writeFloatWave(fixture.getFile(), sourceRate, channels, false), "Write finite float WAV fixture")) return false;
        chop::Processor processor;
        processor.importFile(fixture.getFile());
        const bool completed = waitForImport(processor);
        const auto state = processor.snapshot();
        const bool imported = completed && state->source && state->source->audio.getNumChannels() == channels
            && state->source->sampleRate == sourceRate && finiteAudio(state->source->audio);
        if (!check(imported, channels == 1 ? "Import mono IEEE-float WAV" : "Import stereo IEEE-float WAV")) return false;

        auto layout = processor.getBusesLayout();
        layout.outputBuses.set(1, juce::AudioChannelSet::stereo());
        if (!check(processor.setBusesLayout(layout), "Enable stereo auxiliary output")) return false;
        for (int rate : rates)
            for (int block : blocks)
            {
                ok &= renderMatrixCase(processor, channels, rate, block, 0, 0);
                ok &= renderMatrixCase(processor, channels, rate, block, 1, 2);
                ok &= renderMatrixCase(processor, channels, rate, block, 7, 0); // Disabled output falls back to master.
            }
    }
    return check(ok, "210 render cases: sample rate, block size, MIDI timing, gate, auxiliary routing, silence and finite output");
}

bool testGateOverflow(chop::Processor& processor)
{
    configureMatrixPad(processor, 0);
    processor.update([](chop::State& state) { state.pads[63] = chop::Pad{}; });
    processor.prepareToPlay(44100, 512);
    juce::AudioBuffer<float> audio(2, 512);
    juce::MidiBuffer midi;
    processor.triggerPad(0, true);
    for (int i = 0; i < 255; ++i)
        processor.triggerPad(63, (i & 1) == 0);
    processor.triggerPad(0, false); // Full UI queue: this release must survive overflow.
    processor.processBlock(audio, midi);
    processor.processBlock(audio, midi);
    bool ok = check(!processor.padActive(0) && finiteAudio(audio)
                    && audio.getMagnitude(0, audio.getNumSamples()) < 1.0e-7f,
                    "Gate release survives full UI event queue");
    processor.triggerPad(0, true);
    processor.processBlock(audio, midi);
    ok &= check(processor.padActive(0) && finiteAudio(audio)
                && audio.getMagnitude(0, audio.getNumSamples()) > 0.001f,
                "Gate pad can retrigger after queue overflow");
    processor.triggerPad(0, false);
    processor.processBlock(audio, midi);
    ok &= check(!processor.padActive(0), "Gate pad releases normally after queue overflow");
    processor.releaseResources();
    return ok;
}

// Independent fixtures for the four supported on-disk state versions.
juce::MemoryBlock makeStateFixture(int version, bool malformedAudio = false, bool oversized = false)
{
    constexpr int samples = 4096;
    juce::MemoryOutputStream out;
    out.writeInt(0x43535431);
    out.writeInt(version);
    out.writeInt(0); out.writeInt(16); out.writeDouble(120.0);
    out.writeFloat(0.5f); out.writeBool(true); out.writeBool(false); out.writeBool(false); out.writeInt(2);
    if (version >= 4) out.writeBool(false);
    for (int i = 0; i < 64; ++i)
    {
        for (int value : {0, i == 0 ? samples : 0, 36 + i % 16, 0, 0, 0}) out.writeInt(value);
        if (version >= 2) out.writeInt(0);
        for (float value : {0.0f, 0.0f, 1.0f, 0.85f, 0.0f, 0.0f, 18000.0f, 0.707f, 0.002f, 0.005f})
            out.writeFloat(value);
        out.writeBool(false); out.writeBool(false);
    }
    out.writeBool(true);
    out.writeString("State fixture v" + juce::String(version));
    out.writeDouble(44100.0); out.writeDouble(120.0); out.writeInt(0); out.writeString("--");
    out.writeInt(2); out.writeInt(oversized ? 48000001 : samples);
    for (int channel = 0; channel < 2; ++channel)
        for (int i = 0; i < samples; ++i)
            out.writeFloat(malformedAudio && i == 0 ? std::numeric_limits<float>::quiet_NaN()
                           : malformedAudio && i == 1 ? std::numeric_limits<float>::infinity() : 0.25f);
    if (version >= 2)
    {
        out.writeInt(0);
        if (version >= 3) out.writeInt(0);
        for (int stem = 0; stem < 4; ++stem)
        {
            out.writeFloat(1.0f); out.writeBool(false); out.writeBool(false); out.writeBool(false);
        }
    }
    return out.getMemoryBlock();
}

bool restoreState(chop::Processor& processor, const juce::MemoryBlock& bytes)
{
    return processor.restoreState(bytes.getData(), static_cast<int>(bytes.getSize()));
}

std::shared_ptr<chop::AudioSource> makePreviewSource(int channels, int rate, float sign = 1.0f)
{
    constexpr int frames = 4096;
    auto source = std::make_shared<chop::AudioSource>();
    source->name = "Whole audio preview fixture";
    source->sampleRate = rate;
    source->audio.setSize(channels, frames);
    for (int frame = 0; frame < frames; ++frame)
        for (int channel = 0; channel < channels; ++channel)
        {
            // Ramps reveal skipped/repeated samples, channel swaps and accidental pad effects.
            const float value = 0.1f + static_cast<float>(frame) * 0.00008f;
            source->audio.setSample(channel, frame, sign * (channel == 0 ? value : -value * 0.5f));
        }
    return source;
}

bool previewBlockMatches(const juce::AudioBuffer<float>& audio, const chop::AudioSource& source,
                         double position, double hostRate)
{
    const int frames = source.audio.getNumSamples();
    const double step = source.sampleRate / hostRate;
    for (int sample = 0; sample < audio.getNumSamples(); ++sample, position += step)
        for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        {
            float expected = 0.0f;
            if (channel < 2 && position < frames)
            {
                const int sourceChannel = std::min(channel, source.audio.getNumChannels() - 1);
                const int index = static_cast<int>(position);
                const int next = std::min(index + 1, frames - 1);
                const float fraction = static_cast<float>(position - index);
                const auto a = source.audio.getSample(sourceChannel, index);
                const auto b = source.audio.getSample(sourceChannel, next);
                expected = a + (b - a) * fraction;
            }
            const float actual = audio.getSample(channel, sample);
            if (!std::isfinite(actual) || std::abs(actual - expected) > 2.0e-6f) return false;
        }
    return true;
}

bool silentAudio(const juce::AudioBuffer<float>& audio)
{
    if (!finiteAudio(audio)) return false;
    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        if (audio.getMagnitude(channel, 0, audio.getNumSamples()) > 1.0e-7f) return false;
    return true;
}

bool testWholeAudioPreview()
{
    constexpr int hostRate = 48000;
    bool ok = true;
    for (const int channels : {1, 2})
    {
        auto source = makePreviewSource(channels, channels == 1 ? 24000 : 96000);
        auto stem = makePreviewSource(2, static_cast<int>(source->sampleRate), -1.0f);
        chop::Processor processor;
        processor.update([&](chop::State& state) {
            state.source = source;
            state.stems.fill(stem);
            state.stemMute.fill(true);
            state.count = 2;
            for (int index = 0; index < 2; ++index)
            {
                auto& pad = state.pads[static_cast<size_t>(index)];
                pad.start = index * 64;
                pad.end = (index + 1) * 64;
                pad.gain = 0.0f;
                pad.pitch = 12.0f;
                pad.reverse = true;
                pad.drive = 1.0f;
            }
        });
        juce::MemoryBlock before;
        processor.getStateInformation(before);
        auto layout = processor.getBusesLayout();
        layout.outputBuses.set(1, juce::AudioChannelSet::stereo());
        if (!check(processor.setBusesLayout(layout), "Enable auxiliary bus for whole-audio preview")) return false;
        processor.prepareToPlay(hostRate, 512);
        juce::AudioBuffer<float> audio(processor.getTotalNumOutputChannels(), 512);
        juce::MidiBuffer midi;
        const double step = source->sampleRate / hostRate;

        processor.playPreview(0);
        double position = 0.0;
        bool correct = true;
        constexpr int blocks[] = {64, 512, 7, 128};
        int block = 0;
        while (position < source->audio.getNumSamples())
        {
            audio.setSize(processor.getTotalNumOutputChannels(), blocks[block++ % 4]);
            processor.processBlock(audio, midi);
            correct &= previewBlockMatches(audio, *source, position, hostRate);
            position += audio.getNumSamples() * step;
            if (position < source->audio.getNumSamples())
                correct &= processor.previewPlaying() && processor.previewSource() == 0
                    && processor.previewSample() == static_cast<int>(position);
        }
        ok &= check(correct, channels == 1 ? "Whole mono audio at 24-to-48 kHz crosses chops, plays raw to master stereo"
                                            : "Whole stereo audio at 96-to-48 kHz crosses chops, plays raw to master stereo");
        processor.processBlock(audio, midi);
        ok &= check(silentAudio(audio) && !processor.previewPlaying() && processor.previewSample() == -1
                    && processor.previewSource() == -1 && processor.playhead() == -1 && processor.playheadSource() == -1
                    && !processor.padActive(0), "Natural end stops preview, clears playhead and leaves pads inactive");

        audio.setSize(processor.getTotalNumOutputChannels(), 512);
        processor.playPreview(0, 256);
        processor.processBlock(audio, midi);
        const auto resume = processor.previewSample();
        ok &= check(previewBlockMatches(audio, *source, 256.0, hostRate) && resume == 256 + static_cast<int>(512 * step),
                    "Preview starts at selected source frame");
        processor.pausePreview();
        processor.processBlock(audio, midi);
        ok &= check(silentAudio(audio) && !processor.previewPlaying() && processor.previewSource() == 0
                    && processor.previewSample() == resume, "Pause is silent and retains the next source frame");
        processor.playPreview(0, resume);
        processor.processBlock(audio, midi);
        ok &= check(previewBlockMatches(audio, *source, static_cast<double>(resume), hostRate), "Preview resumes at paused frame");
        processor.playPreview(0, 2048);
        processor.processBlock(audio, midi);
        ok &= check(previewBlockMatches(audio, *source, 2048.0, hostRate), "Seek during preview starts at requested frame");
        processor.stopPreview();
        processor.processBlock(audio, midi);
        ok &= check(silentAudio(audio) && !processor.previewPlaying() && processor.previewSample() == -1
                    && processor.previewSource() == -1 && processor.playhead() == -1 && processor.playheadSource() == -1,
                    "Stop silences preview and resets transport");

        processor.playPreview(1, 256);
        processor.processBlock(audio, midi);
        ok &= check(previewBlockMatches(audio, *stem, 256.0, hostRate) && processor.previewSource() == 1,
                    "Entire stem preview uses raw stem, even with stem mixer muted");
        processor.playPreview(99);
        processor.processBlock(audio, midi);
        ok &= check(silentAudio(audio) && !processor.previewPlaying() && processor.previewSample() == -1
                    && processor.previewSource() == -1, "Invalid preview source stops existing preview safely");
        processor.playPreview(0, -999);
        processor.processBlock(audio, midi);
        ok &= check(previewBlockMatches(audio, *source, 0.0, hostRate), "Out-of-range negative seek begins at first frame");
        juce::MemoryBlock duringPreview;
        processor.getStateInformation(duringPreview);
        ok &= check(before.getSize() > 0 && before == duringPreview, "Preview activity leaves v4 serialized project and pad settings byte-identical");
        if (!check(restoreState(processor, makeStateFixture(4)), "Replace project during active preview")) return false;
        processor.processBlock(audio, midi);
        ok &= check(silentAudio(audio) && !processor.previewPlaying() && processor.previewSample() == -1
                    && processor.previewSource() == -1, "Restoring different source clears active preview");

        processor.playPreview(0, 20);
        if (!check(restoreState(processor, makeStateFixture(4)), "Replace project before queued preview begins")) return false;
        processor.processBlock(audio, midi);
        ok &= check(silentAudio(audio) && !processor.previewPlaying() && processor.previewSource() == -1,
                    "Queued preview does not start on replacement project");
        processor.playPreview(0);
        processor.processBlock(audio, midi);
        constexpr int noteOffset = 64;
        midi.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), noteOffset);
        processor.processBlock(audio, midi);
        bool previewBeforePanic = true;
        for (int sample = 0; sample < noteOffset; ++sample)
            for (int channel = 0; channel < 2; ++channel)
                previewBeforePanic &= std::abs(audio.getSample(channel, sample) - 0.25f) < 2.0e-6f;
        ok &= check(previewBeforePanic && !processor.previewPlaying()
                    && audio.getMagnitude(0, noteOffset, audio.getNumSamples() - noteOffset) < 1.0e-7f,
                    "MIDI all-sound-off stops preview at the event offset");
        processor.playPreview(0);
        processor.processBlock(audio, midi);
        midi.addEvent(juce::MidiMessage::noteOn(1, 36, static_cast<juce::uint8>(127)), noteOffset);
        processor.processBlock(audio, midi);
        bool previewBeforeNote = true;
        for (int sample = 0; sample < noteOffset; ++sample)
            for (int channel = 0; channel < 2; ++channel)
                previewBeforeNote &= std::abs(audio.getSample(channel, sample) - 0.25f) < 2.0e-6f;
        ok &= check(!processor.previewPlaying() && processor.previewSample() == -1 && processor.padActive(0)
                    && previewBeforeNote && finiteAudio(audio) && audio.getSample(0, noteOffset) < 0.25f
                    && audio.getMagnitude(0, noteOffset, audio.getNumSamples() - noteOffset) > 0.001f,
                    "Mid-block MIDI pad interrupts preview at note offset and uses the restored chop");
        processor.releaseResources();
        processor.prepareToPlay(hostRate, 512);
        processor.playPreview(0);
        processor.processBlock(audio, midi);
        processor.releaseResources();
        ok &= check(!processor.previewPlaying() && processor.previewSample() == -1 && processor.previewSource() == -1,
                    "Release resources resets preview");
    }
    return ok;
}

bool testMalformedInputs()
{
    bool ok = true;
    chop::Processor processor;
    for (int version : {1, 2, 3, 4})
    {
        const bool accepted = restoreState(processor, makeStateFixture(version));
        const auto restored = processor.snapshot();
        const auto description = "Restore valid embedded state v" + juce::String(version);
        ok &= check(accepted && restored->source && restored->source->name == "State fixture v" + juce::String(version)
                    && restored->source->audio.getNumSamples() == 4096 && restored->pads[0].end == 4096
                    && finiteAudio(restored->source->audio), description.toRawUTF8());
    }
    const auto prior = processor.snapshot();
    if (!prior->source) return false;
    auto truncated = makeStateFixture(4);
    truncated.setSize(truncated.getSize() - 100);
    ok &= check(!restoreState(processor, truncated) && processor.snapshot() == prior, "Truncated state preserves prior project");
    ok &= check(!restoreState(processor, makeStateFixture(4, false, true)) && processor.snapshot() == prior, "Oversized state preserves prior project");
    ok &= check(!processor.restoreState(nullptr, 1) && processor.snapshot() == prior, "Null state input preserves prior project");
    ok &= check(!restoreState(processor, makeStateFixture(4, true)) && processor.snapshot() == prior,
                "Non-finite embedded audio rejected with prior project intact");

    juce::TemporaryFile malformed(".wav"), recovered(".wav");
    if (!check(writeFloatWave(malformed.getFile(), 44100, 2, true), "Write malformed float WAV")) return false;
    processor.importFile(malformed.getFile());
    ok &= check(waitForImport(processor), "Malformed float WAV worker completes");
    const auto afterImport = processor.snapshot();
    ok &= check(afterImport->source && finiteAudio(afterImport->source->audio),
                "Non-finite imported audio rejected or sanitized");
    processor.importFile(juce::File{}); // Invalid path must not destroy the loaded project.
    ok &= check(waitForImport(processor) && processor.snapshot() == afterImport, "Invalid import preserves loaded project and clears busy state");
    if (!check(writeFloatWave(recovered.getFile(), 48000, 2, false), "Write recovery WAV")) return false;
    processor.importFile(recovered.getFile());
    const bool complete = waitForImport(processor);
    const auto recoveredState = processor.snapshot();
    const bool recoveredValid = complete && recoveredState->source && recoveredState->source->name == recovered.getFile().getFileName()
        && recoveredState->source->sampleRate == 48000 && finiteAudio(recoveredState->source->audio);
    ok &= check(recoveredValid, "Valid import succeeds after malformed input");
    if (recoveredValid)
    {
        ok &= check(renderMatrixCase(processor, 2, 44100, 512, 0, 0), "Recovered project renders finite audio");
        ok &= testGateOverflow(processor);
    }
    return ok;
}

bool testStemInputValidation()
{
#if CHOP_HAS_ONNX
    // A deliberately non-model file lets invalid inputs reach validation without loading ONNX.
    juce::TemporaryFile model(".onnx");
    if (!model.getFile().replaceWithText("invalid model placeholder")) return false;
    chop::AudioSource input;
    input.audio.setSize(2, 4096);
    input.audio.clear();
    input.audio.setSample(1, 10, std::numeric_limits<float>::infinity());
    bool rejectedSamples = false, rejectedRate = false;
    try { chop::separateAudio(input, model.getFile(), [](float) { return true; }); }
    catch (const std::runtime_error& error) { rejectedSamples = juce::String(error.what()).contains("non-finite"); }
    input.audio.clear();
    input.sampleRate = std::numeric_limits<double>::quiet_NaN();
    try { chop::separateAudio(input, model.getFile(), [](float) { return true; }); }
    catch (const std::runtime_error& error) { rejectedRate = juce::String(error.what()).contains("sample rate"); }
    bool ok = check(rejectedSamples, "Stem engine rejects invalid right-channel sample before model load");
    ok &= check(rejectedRate, "Stem engine rejects non-finite rate before model load");
    return ok;
#else
    std::cout << "SKIP Stem input validation (ONNX disabled in this build)\n";
    return true;
#endif
}

bool benchmarkCallbacks()
{
    constexpr int sourceRate = 48000;
    constexpr int frames = sourceRate * 10;
    constexpr int warmupBlocks = 16;
    constexpr int measuredBlocks = 256;
    auto source = std::make_shared<chop::AudioSource>();
    source->sampleRate = sourceRate;
    source->audio.setSize(2, frames);
    for (int channel = 0; channel < 2; ++channel)
        for (int frame = 0; frame < frames; ++frame)
            source->audio.setSample(channel, frame, static_cast<float>(0.01 * std::sin(2.0 * juce::MathConstants<double>::pi
                * (channel == 0 ? 220.0 : 330.0) * frame / sourceRate)));

    std::cout << "benchmark_source=stereo_sine_220_330Hz,source_rate=" << sourceRate
              << ",warmup_blocks=" << warmupBlocks << ",measured_blocks=" << measuredBlocks << '\n';
    std::cout << "rate_hz,block_frames,voices,workload,p50_us,p95_us,p99_us,max_us,deadline_us,max_deadline_ratio,verified\n";
    std::cout << std::fixed << std::setprecision(3);
    bool ok = true;
    for (int rate : {44100, 48000, 96000})
        for (int block : {64, 512})
            for (int voiceCount : {1, 16, 32})
                for (bool effects : {false, true})
                {
                    chop::Processor processor;
                    processor.update([&](chop::State& state) {
                        state.source = source;
                        for (auto& pad : state.pads)
                        {
                            pad.start = 0;
                            pad.end = frames;
                            if (effects) { pad.drive = 0.5f; pad.stretch = 1.5f; }
                        }
                    });
                    processor.prepareToPlay(rate, block);
                    juce::AudioBuffer<float> audio(2, block);
                    juce::MidiBuffer midi;
                    for (int pad = 0; pad < voiceCount; ++pad) processor.triggerPad(pad, true);
                    for (int i = 0; i < warmupBlocks; ++i) processor.processBlock(audio, midi);

                    std::array<double, measuredBlocks> elapsed{};
                    for (auto& duration : elapsed)
                    {
                        const auto started = std::chrono::steady_clock::now();
                        processor.processBlock(audio, midi);
                        const auto finished = std::chrono::steady_clock::now();
                        duration = std::chrono::duration<double, std::micro>(finished - started).count();
                    }
                    bool verified = finiteAudio(audio) && audio.getMagnitude(0, block) > 0.000001f;
                    for (int pad = 0; pad < voiceCount; ++pad) verified = verified && processor.padActive(pad);
                    ok = ok && verified;
                    std::sort(elapsed.begin(), elapsed.end());
                    auto percentile = [&elapsed](double fraction) {
                        const auto rank = static_cast<size_t>(std::ceil(fraction * static_cast<double>(elapsed.size())));
                        return elapsed[rank - 1];
                    };
                    const double deadline = static_cast<double>(block) / rate * 1.0e6;
                    std::cout << rate << ',' << block << ',' << voiceCount << ',' << (effects ? "drive_stretch" : "default")
                              << ',' << percentile(0.50) << ',' << percentile(0.95) << ',' << percentile(0.99)
                              << ',' << elapsed.back() << ',' << deadline << ',' << elapsed.back() / deadline
                              << ',' << (verified ? "true" : "false") << '\n';
                }
    return ok;
}

bool controlsFit(juce::AudioProcessorEditor& editor, int width, int height)
{
    editor.setSize(width,height);
    bool valid=true;
    const auto bounds=editor.getLocalBounds();
    auto interactive=[](const juce::Component* child) {
        return child->isVisible() && dynamic_cast<const juce::ResizableCornerComponent*>(child)==nullptr;
    };
    for(int i=0;i<editor.getNumChildComponents();++i)
    {
        const auto* child=editor.getChildComponent(i);
        if(!interactive(child))continue;
        if(child->getBounds().isEmpty()||!bounds.contains(child->getBounds()))
        {
            std::cout<<"Control outside editor: "<<child->getName()<<'\n';valid=false;
        }
        for(int j=i+1;j<editor.getNumChildComponents();++j)
        {
            const auto* other=editor.getChildComponent(j);
            if(interactive(other)&&child->getBounds().intersects(other->getBounds()))
            {
                std::cout<<"Overlapping controls: "<<child->getName()<<" / "<<other->getName()<<'\n';valid=false;
            }
        }
    }
    return valid;
}
}

int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI initialise;
    if (argc == 2 && juce::String(argv[1]) == "--matrix")
    {
        bool ok = testRenderMatrix();
        ok &= testWholeAudioPreview();
        ok &= testMalformedInputs();
        ok &= testStemInputValidation();
        return ok ? 0 : 1;
    }
    if (argc == 2 && juce::String(argv[1]) == "--benchmark")
        return benchmarkCallbacks() ? 0 : 1;
    chop::Processor processor;
    const bool aiTest=argc>=3 && juce::String(argv[1])=="--ai";
    const int fixtureLength=44100*(aiTest?30:1);
    juce::AudioBuffer<float> fixture(2, fixtureLength);
    fixture.clear();
    // Deterministic impulse train for checking audio import and slice playback.
    for (int start = 0; start < fixtureLength; start += 5512)
        for (int i = 0; i < 512 && start + i < fixtureLength; ++i)
        {
            const auto value = static_cast<float>(i % 2 == 0 ? 1 : -1) * (512 - i) / 512.0f;
            fixture.setSample(0, start + i, value);
            fixture.setSample(1, start + i, value);
        }
    const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("ChopStation-Test", ".wav");
    juce::WavAudioFormat format;
    {
        auto stream = file.createOutputStream();
        if (!stream) return 1;
        std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(), 44100, 2, 16, {}, 0));
        if (!writer) return 1;
        stream.release();
        if (!writer->writeFromAudioSampleBuffer(fixture, 0, fixtureLength)) return 1;
    }
    processor.importFile(file);
    for (int i = 0; i < 500 && processor.importing(); ++i) juce::Thread::sleep(10);
    const auto state = processor.snapshot();
    bool ok = check(state->source != nullptr, "WAV import");
    if (!ok) { file.deleteFile(); return 1; }
    ok &= check(state->pads[0].end > state->pads[0].start && state->pads[15].end == fixtureLength, "16 ordered slices");
    processor.prepareToPlay(44100, 512);
    juce::AudioBuffer<float> audio(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 36, static_cast<juce::uint8>(127)), 0);
    processor.processBlock(audio, midi);
    ok &= check(audio.getMagnitude(0, 512) > 0.001f, "MIDI triggers source audio");

    processor.update([](chop::State& s) { s.mode = chop::ChopMode::grid; s.count = 32; });
    processor.rechop();
    const auto expanded = processor.snapshot();
    ok &= check(expanded->pads[31].end == fixtureLength && expanded->pads[32].end == 0, "32 slices mapped across banks");
    processor.moveBoundary(1, 900);
    const auto edited = processor.snapshot();
    ok &= check(edited->pads[0].end == edited->pads[1].start && edited->pads[0].end > 0, "Marker edit preserves adjacent slices");
    juce::MemoryBlock saved;
    processor.getStateInformation(saved);
    file.deleteFile();
    chop::Processor restored;
    restored.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    const auto reopened = restored.snapshot();
    ok &= check(reopened->source != nullptr && reopened->source->audio.getNumSamples() == fixtureLength && reopened->pads[0].end == edited->pads[0].end, "Embedded source and markers restore after original is removed");
    if (!reopened->source) return 1;
    auto monoOwner=std::make_unique<chop::Processor>();
    auto& monoProcessor=*monoOwner;
    monoProcessor.setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
    monoProcessor.update([](chop::State& s){
        s.bank=0;
        for(int i=0;i<2;++i)
        {
            auto& p=s.pads[static_cast<size_t>(i)];p.start=0;p.end=s.source->audio.getNumSamples();
            p.pan=i==0?-1.f:1.f;p.release=0.5f;p.choke=0;p.gate=false;
        }
    });
    monoProcessor.prepareToPlay(44100,512);
    juce::AudioBuffer<float> monoAudio(2,512);juce::MidiBuffer monoMidi;
    monoProcessor.triggerPad(0,true);monoProcessor.triggerPad(1,true);
    monoProcessor.processBlock(monoAudio,monoMidi);
    ok &= check(monoProcessor.padActive(0)&&monoProcessor.padActive(1),"Polyphonic mode allows overlapping pads");
    monoProcessor.update([](chop::State& s){s.monoPads=true;});
    monoProcessor.processBlock(monoAudio,monoMidi);
    ok &= check(!monoProcessor.padActive(0)&&monoProcessor.padActive(1),"Enabling Mono pads retains the most recent pad");
    monoProcessor.prepareToPlay(44100,512);
    juce::AudioBuffer<float> shortBlock(2,128);
    monoProcessor.triggerPad(0,true);monoProcessor.processBlock(shortBlock,monoMidi);
    monoMidi.addEvent(juce::MidiMessage::noteOn(1,37,static_cast<juce::uint8>(127)),0);
    monoProcessor.processBlock(monoAudio,monoMidi);monoMidi.clear();
    ok &= check(!monoProcessor.padActive(0)&&monoProcessor.padActive(1)&&monoAudio.getMagnitude(0,128,384)<0.00001f&&monoAudio.getMagnitude(1,512)>0.001f,"Mono MIDI trigger chokes previous pad with short fade");
    monoProcessor.triggerPad(0,true);monoProcessor.processBlock(monoAudio,monoMidi);
    ok &= check(monoProcessor.padActive(0)&&!monoProcessor.padActive(1),"Mono mouse trigger chokes previous pad");
    juce::MemoryBlock monoBytes;monoProcessor.getStateInformation(monoBytes);
    auto monoRestored=std::make_unique<chop::Processor>();monoRestored->setStateInformation(monoBytes.getData(),static_cast<int>(monoBytes.getSize()));
    ok &= check(monoRestored->snapshot()->monoPads,"Mono pads setting restores from project state");
    const auto drumSamples = chop::findBeatSamples(*reopened->source,1,120.0,true);
    ok &= check(!drumSamples.empty() && std::all_of(drumSamples.begin(),drumSamples.end(),[&](const auto& r){return r.start>=0&&r.end<=fixtureLength&&r.end>r.start;}),"Beat kit finds valid transient samples");
    chop::AudioSource silent;
    silent.audio.setSize(1,44100);silent.audio.clear();
    ok &= check(chop::findBeatSamples(silent,3,120.0,true).empty(),"Beat kit leaves silent stems empty");
    chop::Processor excerptState;
    excerptState.setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
    excerptState.update([](chop::State& s){
        const auto& original=*s.source;
        auto stem=std::make_shared<chop::AudioSource>();
        stem->name="Drums";stem->sampleRate=original.sampleRate;
        s.stemOffset=200;
        stem->audio.setSize(2,1000);
        for(int ch=0;ch<2;++ch)stem->audio.copyFrom(ch,0,original.audio,ch,s.stemOffset,1000);
        chop::analyse(*stem);s.stems[0]=stem;s.mode=chop::ChopMode::beatKit;s.focus=1;
        s.pads[0].source=1;s.pads[0].start=0;s.pads[0].end=1000;
    });
    juce::MemoryBlock excerptBytes;excerptState.getStateInformation(excerptBytes);
    chop::Processor reopenedExcerpt;reopenedExcerpt.setStateInformation(excerptBytes.getData(),static_cast<int>(excerptBytes.getSize()));
    const auto excerpt=reopenedExcerpt.snapshot();
    ok &= check(excerpt->source&&excerpt->stems[0]&&excerpt->stemOffset==200&&excerpt->stems[0]->audio.getNumSamples()==1000&&excerpt->mode==chop::ChopMode::beatKit&&excerpt->pads[0].source==1,"Embedded excerpt and beat kit restore with original audio");
    auto mixerProcessor=std::make_unique<chop::Processor>();
    mixerProcessor->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
    mixerProcessor->update([](chop::State& s){
        for(auto& stem:s.stems)stem=std::make_shared<chop::AudioSource>(*s.source);
        s.stemMute.fill(true);s.bank=0;s.focus=0;
        s.pads[0].source=0;s.pads[0].start=0;s.pads[0].end=s.source->audio.getNumSamples();
    });
    mixerProcessor->prepareToPlay(44100,512);
    mixerProcessor->triggerPad(0,true);mixerProcessor->processBlock(audio,midi);
    ok &= check(audio.getMagnitude(0,audio.getNumSamples())<0.00001f,"Muting all stems silences original mix pads");
    mixerProcessor->update([](chop::State& s){s.stemMute[0]=false;s.stemSolo[0]=true;});
    mixerProcessor->prepareToPlay(44100,512);mixerProcessor->triggerPad(0,true);mixerProcessor->processBlock(audio,midi);
    ok &= check(audio.getMagnitude(0,audio.getNumSamples())>0.001f,"Soloed full-length stem plays through original mix pad");
    if(aiTest)
    {
        const double started=juce::Time::getMillisecondCounterHiRes();
        restored.separateStems(juce::File(juce::String::fromUTF8(argv[2])));
        for(int i=0;i<6000 && restored.isSeparating();++i)juce::Thread::sleep(100);
        const auto separated=restored.snapshot();
        bool complete=true;
        for(const auto& stem:separated->stems)complete=complete&&stem&&stem->audio.getNumSamples()==fixtureLength&&stem->audio.getNumChannels()==2;
        std::cout<<restored.statusText()<<" in "<<(juce::Time::getMillisecondCounterHiRes()-started)/1000.0<<" s\n";
        ok &= check(complete,"Offline HTDemucs creates four aligned stereo stems");
        if(complete)
        {
            double signalEnergy=0,errorEnergy=0;bool finite=true;
            for(int channel=0;channel<2;++channel)
                for(int i=0;i<fixtureLength;++i)
                {
                    const float reference=separated->source->audio.getSample(channel,i);
                    float reconstructed=0;
                    for(const auto& stem:separated->stems){const float value=stem->audio.getSample(channel,i);finite=finite&&std::isfinite(value);reconstructed+=value;}
                    signalEnergy+=reference*reference;const double error=reference-reconstructed;errorEnergy+=error*error;
                }
            ok &= check(finite,"All separated audio samples are finite");
            std::cout<<"Stem-sum relative RMS error: "<<std::sqrt(errorEnergy/std::max(signalEnergy,1.0e-9))<<'\n';
            restored.update([](chop::State& s){s.focus=1;s.count=16;s.mode=chop::ChopMode::smart;});
            restored.rechop();
            ok &= check(restored.snapshot()->pads[0].source==1,"Chop selected drum stem");
            restored.prepareToPlay(44100,512);
            juce::AudioBuffer<float> stemPlayback(2,512);juce::MidiBuffer stemMidi;
            stemMidi.addEvent(juce::MidiMessage::noteOn(1,36,static_cast<juce::uint8>(127)),0);
            restored.processBlock(stemPlayback,stemMidi);
            ok &= check(stemPlayback.getMagnitude(0,512)>0.00001f,"MIDI plays the isolated stem");
            restored.update([](chop::State& s){s.pads[1].source=3;s.stemMute[2]=true;});
            juce::MemoryBlock stemState;restored.getStateInformation(stemState);
            chop::Processor reopenedStems;reopenedStems.setStateInformation(stemState.getData(),static_cast<int>(stemState.getSize()));
            const auto stateWithStems=reopenedStems.snapshot();
            ok &= check(stateWithStems->stems[0]!=nullptr&&stateWithStems->focus==1&&stateWithStems->pads[0].source==1&&stateWithStems->pads[1].source==3&&stateWithStems->stemMute[2],"Save and restore embedded stems and source assignments");
            if(argc==4)
            {
                std::unique_ptr<juce::AudioProcessorEditor> editor(reopenedStems.createEditor());
                const auto image=editor->createComponentSnapshot(editor->getLocalBounds());
                juce::PNGImageFormat png;auto stream=juce::File(juce::String::fromUTF8(argv[3])).createOutputStream();
                ok &= check(stream&&png.writeImageToStream(image,*stream),"Render stem mixer editor");
            }
        }
    }
    if(argc==3 && juce::String(argv[1])=="--mp3")
    {
        chop::Processor mp3Processor;
        mp3Processor.importFile(juce::File(juce::String::fromUTF8(argv[2])));
        for(int i=0;i<6000&&mp3Processor.importing();++i)juce::Thread::sleep(10);
        const auto imported=mp3Processor.snapshot();
        std::cout << "MP3 status: " << mp3Processor.statusText() << '\n';
        ok &= check(imported->source!=nullptr&&imported->source->audio.getNumSamples()>1000,"MP3 import and sampling data");
        if(imported->source)
        {
            const auto& source = *imported->source;
            std::cout << "MP3 decoded frames: " << source.audio.getNumSamples() << ", sample rate: " << source.sampleRate << '\n';
            ok &= check(source.audio.getMagnitude(0,source.audio.getNumSamples())>0.01f,"MP3 decoded non-silent audio");
            ok &= check(imported->pads[0].end > imported->pads[0].start, "MP3 slices assigned");
        }
    }
    if(argc==4 && juce::String(argv[1])=="--kit")
    {
        chop::Processor kitProcessor;
        kitProcessor.importFile(juce::File(juce::String::fromUTF8(argv[3])));
        for(int i=0;i<6000&&kitProcessor.importing();++i)juce::Thread::sleep(10);
        const auto imported=kitProcessor.snapshot();
        if(!imported->source) return 1;
        kitProcessor.generateBeatKit(juce::File(juce::String::fromUTF8(argv[2])));
        for(int i=0;i<6000&&kitProcessor.isSeparating();++i)juce::Thread::sleep(100);
        auto kit=kitProcessor.snapshot();
        std::cout<<kitProcessor.statusText()<<'\n';
        ok &= check(kit->mode==chop::ChopMode::beatKit&&kit->hasFullStems(),"AI beat kit created while retaining full-length stems");
        if(kit->mode==chop::ChopMode::beatKit&&kit->hasFullStems())
        {
            std::array<int,4> counts{};
            bool valid=true;
            for(int bank=0;bank<4;++bank)
                for(int i=0;i<16;++i)
                {
                    const auto& p=kit->pads[static_cast<size_t>(bank*16+i)];
                    valid=valid&&p.source==bank+1&&p.start>=0&&p.end<=kit->stems[static_cast<size_t>(bank)]->audio.getNumSamples();
                    if(p.end>p.start)++counts[static_cast<size_t>(bank)];
                }
            std::cout<<"Beat kit pads:"; for(int n:counts)std::cout<<' '<<n; std::cout<<"; full stem length "<<kit->stems[0]->audio.getNumSamples()<<" frames\n";
            ok &= check(valid&&std::accumulate(counts.begin(),counts.end(),0)>0,"Curated banks contain valid isolated samples");
            for(int bank=0;bank<4;++bank)
            {
                kitProcessor.focusSource(bank+1);
                ok &= check(kitProcessor.snapshot()->bank==bank&&kitProcessor.snapshot()->focus==bank+1,"Stem button selects its bank and isolated audio");
                if(counts[static_cast<size_t>(bank)]==0)continue;
                kitProcessor.prepareToPlay(44100,512);
                juce::AudioBuffer<float> rendered(2,512);juce::MidiBuffer note;
                note.addEvent(juce::MidiMessage::noteOn(1,36,static_cast<juce::uint8>(127)),0);
                float peak=0;
                for(int block=0;block<24;++block){kitProcessor.processBlock(rendered,note);note.clear();peak=std::max(peak,rendered.getMagnitude(0,512));}
                ok &= check(peak>0.00001f,"Beat kit pad produces audible isolated audio");
            }
        }
    }
    if(argc==3 && juce::String(argv[1])=="--full-stems")
    {
        constexpr int rate=22050, seconds=310, length=rate*seconds;
        chop::AudioSource longAudio;
        longAudio.sampleRate=rate;longAudio.audio.setSize(1,length);longAudio.audio.clear();
        for(int start:{rate,length-rate*2})
            for(int i=0;i<rate;++i)longAudio.audio.setSample(0,start+i,0.3f*std::sin(2.0f*juce::MathConstants<float>::pi*220.0f*i/rate));
        chop::analyse(longAudio);
        const auto model=juce::File(juce::String::fromUTF8(argv[2]));
        const auto stems=chop::separateAudio(longAudio,model,[](float){return true;});
        bool aligned=true;float firstPeak=0,lastPeak=0;
        for(const auto& stem:stems)
        {
            aligned=aligned&&stem&&stem->audio.getNumSamples()==length&&stem->sampleRate==rate&&stem->audio.getNumChannels()==2;
            if(stem&&stem->audio.getNumSamples()==length&&stem->audio.getNumChannels()==2)
            {
                aligned=aligned&&finiteAudio(stem->audio);
                firstPeak=std::max(firstPeak,stem->audio.getMagnitude(rate,rate));
                lastPeak=std::max(lastPeak,stem->audio.getMagnitude(length-rate*2,rate));
            }
        }
        ok &= check(aligned,"Over-five-minute 22.05 kHz audio produces four finite, full-length, aligned stereo stems");
        ok &= check(firstPeak>0.001f&&lastPeak>0.001f,"Stem audio is present near both start and end of long source");
        if(aligned)
        {
            auto longProcessor=std::make_unique<chop::Processor>();
            auto source=std::make_shared<chop::AudioSource>(std::move(longAudio));
            longProcessor->update([&](chop::State& s){s.source=source;s.stems=stems;});
            for(int id=1;id<=4;++id)
            {
                longProcessor->focusSource(id);
                const auto focused=longProcessor->snapshot();
                ok &= check(focused->hasFullStems()&&focused->focusedAudio()->audio.getNumSamples()==length&&focused->pads[15].end==length,"Stem button uses the entire original timeline");
            }
            longProcessor->generateBeatKit(model);
            for(int i=0;i<1000&&longProcessor->isSeparating();++i)juce::Thread::sleep(10);
            const auto kit=longProcessor->snapshot();
            ok &= check(kit->mode==chop::ChopMode::beatKit&&kit->hasFullStems(),"Beat kit reuses full-length stems without replacing their timeline");
        }
    }
    if (argc == 2)
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor(restored.createEditor());
        const auto image = editor->createComponentSnapshot(editor->getLocalBounds());
        juce::PNGImageFormat png;
        auto output = juce::File(juce::String::fromUTF8(argv[1])).createOutputStream();
        ok &= check(output && png.writeImageToStream(image, *output), "Standalone editor render");
    }
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor(restored.createEditor());
        ok &= check(controlsFit(*editor,1200,760),"Default 1200x760 editor controls fit without overlap");
        ok &= check(controlsFit(*editor,1000,700),"Minimum 1000x700 editor controls fit without overlap");
        ok &= check(controlsFit(*editor,1800,1100),"Large editor controls fit without overlap");
        juce::Slider* attack=nullptr;
        for(int i=0;i<editor->getNumChildComponents();++i)
            if(auto* slider=dynamic_cast<juce::Slider*>(editor->getChildComponent(i));slider&&slider->getName()=="ATTACK")attack=slider;
        ok &= check(attack&&attack->getTextFromValue(0.002)=="2 ms","Attack readout uses real milliseconds");
        if(attack)
        {
            attack->setValue(attack->getValueFromText("17 ms"),juce::sendNotificationSync);
            ok &= check(std::abs(restored.snapshot()->pads[0].attack-0.017f)<0.0001f,"Entering milliseconds changes the underlying seconds value");
        }
    }
    return ok ? 0 : 1;
}
