#pragma once
#include "SliceAnalysis.h"
#include "StemSeparation.h"
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>

namespace chop
{
struct Pad
{
    int start = 0, end = 0, note = 36, choke = 0, output = 0, source = 0;
    float pitch = 0, fine = 0, stretch = 1, gain = 0.85f, pan = 0, drive = 0;
    float cutoff = 18000, resonance = 0.707f, attack = 0.002f, release = 0.005f;
    bool reverse = false, gate = false;
    int filter = 0;
};
struct State
{
    std::shared_ptr<const AudioSource> source;
    StemSources stems;
    std::array<float,4> stemVolume{1,1,1,1};
    std::array<bool,4> stemSolo{}, stemMute{};
    int focus = 0;
    int stemOffset = 0;
    uint64_t sourceGeneration = 0;
    std::array<Pad, 64> pads;
    int bank = 0, count = 16;
    double bpm = 120;
    float sensitivity = 0.5f;
    bool snap = true, fullLevel = false, sync = false, monoPads = false;
    ChopMode mode = ChopMode::smart;
    State() { for (int i = 0; i < 64; ++i) pads[static_cast<size_t>(i)].note = 36 + i % 16; }
    const AudioSource* audioFor(int id) const { return id == 0 ? source.get() : (id >= 1 && id <= 4 ? stems[static_cast<size_t>(id-1)].get() : nullptr); }
    const AudioSource* focusedAudio() const { return audioFor(focus); }
    bool hasFullStems() const
    {
        if (!source || stemOffset != 0) return false;
        return std::all_of(stems.begin(),stems.end(),[this](const auto& stem)
        { return stem && stem->audio.getNumSamples()==source->audio.getNumSamples() && stem->sampleRate==source->sampleRate; });
    }
};

class Processor final : public juce::AudioProcessor
{
public:
    Processor();
    ~Processor() override;
    void prepareToPlay(double, int) override;
    void releaseResources() override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Chop Station"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.1; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Init"; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;
    bool restoreState(const void*, int);
    static constexpr int maxAudioFrames = 48000000;
    // Five stereo source buffers plus sufficient space for the v1-v4 metadata.
    static constexpr int64_t maxSerializedStateBytes = 5LL * 2 * maxAudioFrames * sizeof(float) + 1048576;

    std::shared_ptr<const State> snapshot() const;
    void update(const std::function<void(State&)>& mutate);
    void importFile(const juce::File&);
    void separateStems(const juce::File& model = defaultStemModel(), int requestedFocus = 1);
    void generateBeatKit(const juce::File& model = defaultStemModel());
    void focusSource(int source);
    void cancelSeparation();
    bool isSeparating() const { return separating.load(); }
    float separationProgress() const { return stemProgress.load(); }
    void rechop();
    void moveBoundary(int pad, int sample);
    void addBoundary(int sample);
    void removeBoundary(int pad);
    void triggerPad(int pad, bool down);
    // Whole-source audition transport. Requests are consumed by the audio callback;
    // the published status contains the next source frame, or -1 when stopped.
    void playPreview(int source, int startSample = 0);
    void pausePreview();
    void stopPreview();
    bool previewPlaying() const;
    int previewSample() const;
    int previewSource() const;
    void learn(int pad) { learnPad.store(pad); }
    void applyMidiLearn();
    juce::String statusText() const;
    juce::File exportPad(int pad) const;
    juce::File exportMidi() const;
    void setRecording(bool enabled) { recordRequested.store(enabled); }
    bool isRecording() const { return recordRequested.load(); }
    bool padActive(int pad) const { return activePads[static_cast<size_t>(pad)].load(); }
    float level() const { return peak.load(); }
    float stereoLevel(int channel) const { return channel == 0 ? leftPeak.load() : rightPeak.load(); }
    float stemPeak(int stem) const { return stem >= 0 && stem < 4 ? stemPeaks[static_cast<size_t>(stem)].load() : 0.0f; }
    int playhead() const { return currentSample.load(); }
    int playheadSource() const { return currentSource.load(); }
    bool importing() const { return busy.load(); }
    int learning() const { return learnPad.load(); }

private:
    struct Voice
    {
        const AudioSource* source = nullptr;
        Pad settings;
        int pad = -1, note = -1;
        double position = 0, step = 1, elapsed = 0, duration = 0;
        float velocity = 1, releaseGain = 1, envelope = 0, filterL = 0, filterR = 0, bandL = 0, bandR = 0;
        bool releasing = false, monoChoked = false;
        uint64_t triggerOrder = 0;
    };
    struct Event { int pad; bool down; };
    struct RecordedNote { int note = 0, velocity = 0; double seconds = 0; };
    void publish(std::shared_ptr<State>);
    void startVoice(const State&, int pad, int note, float velocity);
    void stopVoice(int note, int pad = -1);
    void render(const State&, juce::AudioBuffer<float>&, int start, int count);
    void applyPreviewRequest(const State&);
    void renderPreview(const State&, juce::AudioBuffer<float>&, int start, int count);
    void resetPreviewPlayback();
    void publishPreviewStatus();
    void assignSlices(State&);
    void startStemJob(const juce::File&, bool makeKit, int requestedFocus = 1);
    void invalidateSeparation();
    void recordNote(int note, int velocity, int offset);

    mutable std::mutex stateMutex;
    std::shared_ptr<State> current;
    std::vector<std::shared_ptr<State>> retired;
    std::atomic<const State*> realtime { nullptr }, hazard { nullptr };
    juce::ThreadPool workers { 1 };
    std::atomic<bool> busy { false };
    std::atomic<bool> separating { false };
    std::atomic<float> stemProgress { 0 };
    std::atomic<uint64_t> separationGeneration { 0 };
    std::atomic<uint64_t> importGeneration { 0 };
    mutable std::mutex statusMutex;
    juce::String status = "Drop a WAV or MP3 to begin";
    std::array<Voice, 32> voices;
    std::array<std::atomic<bool>, 64> activePads{};
    std::array<Event, 256> events{};
    std::atomic<uint64_t> eventRead { 0 }, eventWrite { 0 };
    // A release dropped by the bounded UI queue is reconciled at its write boundary.
    std::array<std::atomic<uint64_t>, 64> pendingUiReleases{};
    std::atomic<uint64_t> previewRequest { 0 };
    std::atomic<uint32_t> previewStatus { 0 };
    // Audio-thread-owned transport state. The sample buffer is resolved from the
    // current hazard-protected snapshot; this identity is never dereferenced.
    const AudioSource* previewAudio = nullptr;
    int previewSourceId = -1;
    double previewPosition = 0.0;
    bool previewActive = false;
    std::atomic<int> learnPad { -1 }, learnedNote { -1 }, currentSample { -1 }, currentSource { -1 };
    std::atomic<float> peak { 0 }, leftPeak { 0 }, rightPeak { 0 };
    std::array<std::atomic<float>, 4> stemPeaks{};
    std::array<float, 4> blockStemPeaks{};
    std::array<RecordedNote, 8192> recordedNotes{};
    std::atomic<int> recordedCount { 0 };
    std::atomic<bool> recordRequested { false }, recordActive { false };
    int64_t recordClock = 0;
    std::atomic<double> recordedTempo { 120.0 };
    double sampleRate = 44100, hostTempo = 120;
    uint64_t playingGeneration = 0;
    uint64_t nextTriggerOrder = 0;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Processor)
};
}
