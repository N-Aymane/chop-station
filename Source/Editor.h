#pragma once
#include "Processor.h"
#include "StudioTheme.h"

namespace chop
{
class Editor final : public juce::AudioProcessorEditor, private juce::Timer, public juce::FileDragAndDropTarget, public juce::DragAndDropContainer
{
public:
    explicit Editor(Processor&);
    ~Editor() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    bool isInterestedInFileDrag(const juce::StringArray&) override;
    void filesDropped(const juce::StringArray&, int, int) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
private:
    void timerCallback() override;
    void browse();
    void layoutControls();
    void syncInspector();
    bool refreshPreviewSource(const State&);
    void syncPreview(const State&);
    void togglePreview();
    void seekPreview();
    int previewSeekSample(const AudioSource&) const;
    void setMode(ChopMode, int count = 16);
    void paintWaveform(juce::Graphics&, const State&);
    void paintPads(juce::Graphics&, const State&);
    void paintMeter(juce::Graphics&, juce::Rectangle<int>, float, juce::Colour, int segments) const;
    juce::Rectangle<int> waveformPlot() const;
    int hitPad(juce::Point<int>) const;
    void selectPad(int);
    void toggle(juce::TextButton&, bool);
    Processor& processor;
    studio::LookAndFeel theme;
    juce::TextButton open {"Import audio"}, half {"1/2"}, twice {"x2"}, sync {"DAW sync"}, level {"Full level"}, learn {"MIDI learn"};
    juce::TextButton preset {"Preset"};
    juce::TextButton split {"Split stems"}, original {"Original mix"};
    std::array<juce::TextButton,4> stemFocus, stemSolo, stemMute;
    std::array<juce::Slider,4> stemLevel;
    juce::TextButton smart {"Smart chop"}, grid {"Grid chop"}, manual {"Manual"}, snap {"Zero snap"}, rechop {"Re-chop"}, beatKit {"Beat kit"}, zoomOut {"-"}, zoomIn {"+"};
    juce::TextButton reverse {"Reverse"}, gate {"Gate"}, exportAudio {"Export WAV"}, record {"Record MIDI"}, exportMidi {"Drag MIDI"};
    std::array<juce::TextButton,4> banks;
    juce::TextButton monoPads {"Mono pads"};
    juce::TextButton previewPlay {"Play full"}, previewStop {"Stop"};
    juce::Slider previewPosition;
    juce::Label previewStatus, previewTime;
    juce::ComboBox gridCount, filter, choke, routing, controller;
    juce::Slider bpm, sensitivity, scroll;
    struct Knob { juce::Slider slider; juce::Label label; };
    std::array<Knob, 10> knobs;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> transportArea, stemArea, waveArea, waveHeader, previewArea, waveCanvas, padArea, bankArea, inspectorArea, inspectorHeader, inspectorMeter, toolbarArea;
    std::array<juce::Rectangle<int>, 4> stemMeterAreas;
    std::array<juce::Rectangle<int>, 16> rectangles;
    std::shared_ptr<const State> lastState;
    int selected = 0, pressed = -1, hovered = -1, marker = -1;
    int timerTicks = 0;
    bool modelAvailable = false;
    bool previewSeekArmed = false, previewDragging = false, previewAwaitingReset = false;
    const AudioSource* previewFocusedAudio = nullptr;
    uint64_t previewGeneration = 0;
    int previewFocus = -1;
    float meterLeft = 0, meterRight = 0;
    std::array<float,4> stemMeters{};
    bool exporting = false;
    float zoom = 1.0f;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Editor)
};
}
