#include "Editor.h"
#include <algorithm>
#include <cmath>
#include <exception>

namespace chop
{
namespace
{
using namespace studio;
constexpr const char* stemNames[] = {"Drums","Bass","Vocals","Other"};
void text(juce::Graphics& g, juce::String str, juce::Rectangle<int> r, float size, juce::Colour colour,
          int flags = juce::Justification::centredLeft, bool strong = false, bool numeric = false)
{
    g.setColour(colour);
    g.setFont(numeric ? studio::mono(size) : studio::font(size, strong));
    g.drawFittedText(str, r, flags, 1);
}

float sourcePeak(const AudioSource& source)
{
    return source.peaks.empty() ? 0.0f : *std::max_element(source.peaks.begin(), source.peaks.end());
}

float peakAt(const AudioSource& source, double fraction)
{
    if (source.peaks.empty()) return 0.0f;
    const auto index = juce::jlimit(0, static_cast<int>(source.peaks.size()) - 1,
                                  static_cast<int>(fraction * static_cast<double>(source.peaks.size())));
    return source.peaks[static_cast<size_t>(index)];
}

float slicePeak(const AudioSource& source, const Pad& pad)
{
    if (source.peaks.empty() || source.audio.getNumSamples() <= 0 || pad.end <= pad.start) return 0.0f;
    const auto last = static_cast<int>(source.peaks.size()) - 1;
    const auto samples = static_cast<double>(source.audio.getNumSamples());
    const int first = juce::jlimit(0, last, static_cast<int>(pad.start / samples * source.peaks.size()));
    const int end = juce::jlimit(first, last, static_cast<int>((pad.end - 1) / samples * source.peaks.size()));
    return *std::max_element(source.peaks.begin() + first, source.peaks.begin() + end + 1);
}
juce::String sampleTime(int sample, double rate, bool fine = false)
{
    const int seconds = static_cast<int>(sample / rate);
    auto time = juce::String(seconds / 60) + ":" + juce::String(seconds % 60).paddedLeft('0',2);
    if (fine)
        time += "." + juce::String(static_cast<int>(sample / rate * 100.0) % 100).paddedLeft('0',2);
    return time;
}

bool writePresetFile(const juce::File& target, const juce::MemoryBlock& bytes)
{
    if (bytes.getSize() == 0) return false;
    juce::TemporaryFile temporary(target, juce::TemporaryFile::useHiddenFile);
    auto stream = temporary.getFile().createOutputStream();
    if (!stream || !stream->write(bytes.getData(), bytes.getSize())) return false;
    stream->flush();
    const bool complete = stream->getStatus().wasOk();
    stream.reset();
    return complete && temporary.getFile().getSize() == static_cast<juce::int64>(bytes.getSize())
        && temporary.overwriteTargetFileWithTemporary();
}
}
Editor::Editor(Processor& p) : AudioProcessorEditor(p), processor(p)
{
    setLookAndFeel(&theme);
    modelAvailable = stemEngineAvailable();
    for(auto* button:{&half,&twice,&zoomOut,&zoomIn}) button->getProperties().set("studioNumeric",true);
    split.setTooltip("Separate into four stems using the local AI model");
    beatKit.setTooltip("Find a rhythmic passage, separate it with AI, and replace the four banks with beat-ready drum, bass, vocal and instrumental samples");
    monoPads.setTooltip("When enabled, triggering a pad cuts off the previously playing pads with a short click-prevention fade");
    addAndMakeVisible(monoPads);
    monoPads.onClick=[this]{processor.update([](State& s){s.monoPads=!s.monoPads;});};
    exportMidi.setTooltip("Stop recording, then drag the MIDI performance to the DAW");
    exportAudio.setTooltip("Export the selected WAV slice");
    for (auto* c : {&open,&half,&twice,&sync,&level,&learn,&smart,&grid,&manual,&snap,&rechop,&beatKit,&zoomOut,&zoomIn,&reverse,&gate,&exportAudio,&record,&exportMidi,&preset,&split,&original}) addAndMakeVisible(*c);

    previewPlay.setName("Play full audio");
    previewPlay.setTitle("Play or pause full audio");
    previewPlay.setTooltip("Play the entire focused audio from the selected position, independently of the chop pads.");
    previewPlay.getProperties().set("studioPrimary",true);
    previewStop.setName("Stop full audio");
    previewStop.setTitle("Stop full audio");
    previewStop.setTooltip("Stop full audio playback and return to the beginning.");
    previewPlay.onClick = [this] { togglePreview(); };
    previewStop.onClick = [this] {
        processor.stopPreview();
        previewAwaitingReset = processor.previewSample() >= 0;
        previewSeekArmed = false;
        previewPosition.setValue(0,juce::dontSendNotification);
        repaint(previewArea);
    };
    previewPosition.setName("previewPosition");
    previewPosition.setTitle("Full audio playback position");
    previewPosition.setTooltip("Select a position in the entire focused audio. Drag while playing to seek when released.");
    previewPosition.setSliderStyle(juce::Slider::LinearHorizontal);
    previewPosition.setRange(0.0,1.0,0.0);
    previewPosition.setTextBoxStyle(juce::Slider::NoTextBox,true,0,0);
    previewPosition.setColour(juce::Slider::trackColourId,studio::amber);
    previewPosition.setWantsKeyboardFocus(true);
    previewPosition.textFromValueFunction = [this](double fraction) {
        const auto state = processor.snapshot();
        if (const auto* source = state->focusedAudio())
            return sampleTime(static_cast<int>(fraction * source->audio.getNumSamples()),source->sampleRate);
        return juce::String("0:00");
    };
    previewPosition.onDragStart = [this] {
        refreshPreviewSource(*processor.snapshot());
        previewDragging = true;
    };
    previewPosition.onValueChange = [this] {
        if (!previewDragging) seekPreview();
        repaint(previewArea);
    };
    previewPosition.onDragEnd = [this] {
        previewDragging = false;
        seekPreview();
    };
    previewStatus.setTitle("Full audio playback status");
    previewStatus.setFont(studio::font(11.5f,true));
    previewStatus.setJustificationType(juce::Justification::centredLeft);
    previewStatus.setColour(juce::Label::textColourId,studio::secondary);
    previewTime.setTitle("Elapsed and total audio duration");
    previewTime.setFont(studio::mono(13.5f));
    previewTime.setJustificationType(juce::Justification::centredRight);
    previewTime.setColour(juce::Label::textColourId,studio::ink);
    previewStatus.setInterceptsMouseClicks(false,false);
    previewTime.setInterceptsMouseClicks(false,false);
    addAndMakeVisible(previewPlay);
    addAndMakeVisible(previewStop);
    addAndMakeVisible(previewPosition);
    addAndMakeVisible(previewStatus);
    addAndMakeVisible(previewTime);

    split.onClick=[this]{if(processor.isSeparating())processor.cancelSeparation();else processor.separateStems();};
    original.onClick=[this]{processor.focusSource(0);};
    beatKit.onClick=[this]{processor.generateBeatKit();};
    for(size_t i=0;i<4;++i)
    {
        auto& f=stemFocus[i];auto& solo=stemSolo[i];auto& mute=stemMute[i];auto& volume=stemLevel[i];
        const auto colour = studio::stemColours[i+1];
        f.setButtonText(stemNames[i]);
        f.setColour(juce::TextButton::buttonColourId, studio::raised.interpolatedWith(colour, 0.18f));
        f.setColour(juce::TextButton::buttonOnColourId, colour);
        f.setColour(juce::TextButton::textColourOffId, colour.brighter(0.2f));
        solo.setColour(juce::TextButton::buttonOnColourId, colour);
        mute.setColour(juce::TextButton::buttonOnColourId, colour);
        solo.setButtonText("S");mute.setButtonText("M");
        for(auto* button:{&f,&solo,&mute})addAndMakeVisible(*button);
        volume.setRange(0,1.5,0.01);volume.setTextBoxStyle(juce::Slider::NoTextBox,true,0,0);volume.setColour(juce::Slider::trackColourId,colour);addAndMakeVisible(volume);
        f.setTooltip("Focus and play this stem. If separation has not run, start the offline AI model.");
        f.onClick=[this,i]{const int id=static_cast<int>(i+1);const auto state=processor.snapshot();if(state->hasFullStems()||(!modelAvailable&&state->audioFor(id)))processor.focusSource(id);else processor.separateStems(defaultStemModel(),id);};
        solo.onClick=[this,i]{processor.update([i](State& s){s.stemSolo[i]=!s.stemSolo[i];});};
        mute.onClick=[this,i]{processor.update([i](State& s){s.stemMute[i]=!s.stemMute[i];});};
        volume.onValueChange=[this,i]{processor.update([this,i](State& s){s.stemVolume[i]=static_cast<float>(stemLevel[i].getValue());});};
    }
    for (int i=0;i<4;++i) { auto& b = banks[static_cast<size_t>(i)]; b.getProperties().set("studioNumeric",true); b.setButtonText(juce::String::charToString(static_cast<juce::juce_wchar>('A'+i))); addAndMakeVisible(b); b.onClick = [this,i] { processor.update([i](State& s){s.bank=i;if(s.mode==ChopMode::beatKit&&s.stems[static_cast<size_t>(i)])s.focus=i+1;}); selectPad(i*16); }; }
    open.onClick=[this]{browse();}; half.onClick=[this]{processor.update([](State& s){s.bpm=std::max(30.0,s.bpm/2);});}; twice.onClick=[this]{processor.update([](State& s){s.bpm=std::min(300.0,s.bpm*2);});};
    preset.onClick=[safe=juce::Component::SafePointer<Editor>(this)] {
        juce::PopupMenu menu; menu.addItem(1,"Load preset..."); menu.addItem(2,"Save preset...");
        menu.showMenuAsync({},[safe](int result){
            if(!safe || result==0)return;
            const bool saving=result==2;
            safe->chooser=std::make_unique<juce::FileChooser>(saving?"Save Chop Station preset":"Open Chop Station preset",juce::File{},"*.chop");
            const int mode=saving?(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::warnAboutOverwriting):(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles);
            safe->chooser->launchAsync(mode,[safe,saving](const juce::FileChooser& fc){
                if(!safe || fc.getResult()==juce::File{})return;
                const auto file = fc.getResult();
                auto showFailure = [safe](const juce::String& message) {
                    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                          "Preset", message, "OK", safe.getComponent());
                };
                try
                {
                    juce::MemoryBlock bytes;
                    if (saving)
                    {
                        safe->processor.getStateInformation(bytes);
                        if (!writePresetFile(file.withFileExtension("chop"), bytes))
                            showFailure("Could not save the preset. Check available storage and file permissions.");
                    }
                    else
                    {
                        const auto size = file.getSize();
                        if (size <= 0 || size > Processor::maxSerializedStateBytes)
                        {
                            showFailure("The preset is empty or exceeds the supported size.");
                            return;
                        }
                        auto stream = file.createInputStream();
                        if (!stream || stream->getTotalLength() != size)
                        {
                            showFailure("Could not read the complete preset. Your current pads are preserved.");
                            return;
                        }
                        bytes.setSize(static_cast<size_t>(size));
                        auto* destination = static_cast<char*>(bytes.getData());
                        juce::int64 offset = 0;
                        while (offset < size)
                        {
                            const auto count = static_cast<int>(std::min<juce::int64>(size - offset, 1024 * 1024));
                            const auto received = stream->read(destination + offset, count);
                            if (received <= 0) break;
                            offset += received;
                        }
                        if (offset != size || stream->getNumBytesRemaining() != 0)
                        {
                            showFailure("Could not read the complete preset. Your current pads are preserved.");
                            return;
                        }
                        if (!safe->processor.restoreState(bytes.getData(), static_cast<int>(bytes.getSize())))
                            showFailure("The preset could not be restored. Your current pads are preserved.");
                    }
                }
                catch (const std::exception&)
                {
                    showFailure("The preset operation could not be completed. Check available memory and storage.");
                }
            });
        });
    };
    sync.onClick=[this]{processor.update([](State& s){s.sync=!s.sync;});}; level.onClick=[this]{processor.update([](State& s){s.fullLevel=!s.fullLevel;});};
    learn.onClick=[this]{processor.learn(processor.learning() >= 0 ? -1 : selected);};
    smart.onClick=[this]{setMode(ChopMode::smart);}; grid.onClick=[this]{setMode(ChopMode::grid, gridCount.getSelectedId());};
    manual.onClick=[this]{
        if(processor.snapshot()->mode==ChopMode::beatKit)setMode(ChopMode::smart);
        processor.update([](State& s){s.mode=ChopMode::manual;});
    };
    snap.onClick=[this]{processor.update([](State& s){s.snap=!s.snap;});}; rechop.onClick=[this]{processor.rechop();};
    zoomOut.onClick=[this]{zoom=std::max(1.0f,zoom/2);scroll.getProperties().set("visibleFraction",1.0f/zoom);repaint(waveArea);}; zoomIn.onClick=[this]{zoom=std::min(16.0f,zoom*2);scroll.getProperties().set("visibleFraction",1.0f/zoom);repaint(waveArea);};
    reverse.onClick=[this]{processor.update([this](State& s){auto& q=s.pads[static_cast<size_t>(selected)];q.reverse=!q.reverse;});};
    gate.onClick=[this]{processor.update([this](State& s){auto& q=s.pads[static_cast<size_t>(selected)];q.gate=!q.gate;});};
    exportAudio.onClick=[this]{
        auto f=processor.exportPad(selected);
        if(f.existsAsFile()) juce::DragAndDropContainer::performExternalDragDropOfFiles({f.getFullPathName()},false,this);
        else juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Export WAV", "No WAV slice could be exported. Select a populated pad and check available storage.", "OK", this);
    };
    record.onClick=[this]{processor.setRecording(!processor.isRecording());};
    exportMidi.addMouseListener(this,false);
    gridCount.getProperties().set("studioNumeric",true);
    for (int n : {4,8,16,32}) gridCount.addItem(juce::String(n),n);
    gridCount.setSelectedId(16); gridCount.onChange=[this]{if(processor.snapshot()->mode==ChopMode::grid)setMode(ChopMode::grid,gridCount.getSelectedId());};
    filter.addItemList({"Filter off","Low pass","High pass"},1); filter.onChange=[this]{processor.update([this](State& s){s.pads[static_cast<size_t>(selected)].filter=filter.getSelectedId()-1;});};
    choke.addItemList({"Choke off","Group 1","Group 2","Group 3","Group 4"},1); choke.onChange=[this]{processor.update([this](State& s){s.pads[static_cast<size_t>(selected)].choke=choke.getSelectedId()-1;});};
    routing.addItemList({"Master","Out 3-4","Out 5-6","Out 7-8","Out 9-10","Out 11-12","Out 13-14","Out 15-16"},1);routing.onChange=[this]{processor.update([this](State& s){s.pads[static_cast<size_t>(selected)].output=routing.getSelectedId()-1;});};
    controller.addItemList({"Generic GM","Akai MPD/MPK","Maschine","Launchpad","BeatStep"},1);controller.setSelectedId(1);controller.onChange=[this]{const int preset=controller.getSelectedId();processor.update([preset](State& s){for(int i=0;i<64;++i){const int local=i%16;const int note=preset==4 ? 11+(local/4)*10+(local%4) : preset==5 ? 36+(3-local/4)*4+local%4 : 36+local;s.pads[static_cast<size_t>(i)].note=note;}});};
    for(auto* c:{&gridCount,&filter,&choke,&routing,&controller})addAndMakeVisible(*c);
    bpm.setName("BPM");bpm.setRange(30,300,0.1); bpm.setSliderStyle(juce::Slider::IncDecButtons); bpm.setTextBoxStyle(juce::Slider::TextBoxLeft,false,89,29); bpm.setTextValueSuffix(" BPM"); bpm.onValueChange=[this]{processor.update([this](State& s){s.bpm=bpm.getValue();});};
    sensitivity.setName("sensitivity");sensitivity.setRange(0,1,0.01); sensitivity.setTextBoxStyle(juce::Slider::NoTextBox,true,0,0); sensitivity.onValueChange=[this]{processor.update([this](State& s){s.sensitivity=static_cast<float>(sensitivity.getValue());});};
    scroll.setName("waveformScroll");scroll.setRange(0,1,0.001);scroll.setTextBoxStyle(juce::Slider::NoTextBox,true,0,0);scroll.onValueChange=[this]{repaint(waveArea);};
    for(auto* c:{&bpm,&sensitivity,&scroll})addAndMakeVisible(*c);
    const std::array<const char*,10> titles {"PITCH","FINE","STRETCH","DRIVE","CUTOFF","RESONANCE","ATTACK","RELEASE","VOLUME","PAN"};
    const std::array<double,10> low {-12,-100,0.5,0,20,0.1,0.002,0.002,0,-1}, high {12,100,2,1,20000,2,0.25,0.5,1.5,1};
    const std::array<float Pad::*,10> members {&Pad::pitch,&Pad::fine,&Pad::stretch,&Pad::drive,&Pad::cutoff,&Pad::resonance,&Pad::attack,&Pad::release,&Pad::gain,&Pad::pan};
    for (size_t i=0;i<knobs.size();++i)
    {
        auto& k=knobs[i];k.slider.setName(titles[i]);k.slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);k.slider.setTextBoxStyle(juce::Slider::TextBoxBelow,false,83,22);k.slider.setRange(low[i],high[i], i==0?1:0.001); k.slider.setNumDecimalPlacesToDisplay(i==4||i==1?0:2);
        k.slider.setRotaryParameters(juce::MathConstants<float>::pi*1.25f,juce::MathConstants<float>::pi*2.75f,true);
        if(i==0)k.slider.setTextValueSuffix(" st");
        if(i==1)k.slider.setTextValueSuffix(" ct");
        if(i==4)k.slider.setTextValueSuffix(" Hz");
        if(i==6||i==7)
        {
            k.slider.textFromValueFunction=[](double seconds){return juce::String(seconds*1000.0,0)+" ms";};
            k.slider.valueFromTextFunction=[](const juce::String& value){return value.getDoubleValue()/1000.0;};
        }
        k.slider.updateText();
        if(i==4)k.slider.setSkewFactorFromMidPoint(1500);
        k.label.setText(titles[i],juce::dontSendNotification);k.label.setJustificationType(juce::Justification::centred);k.label.setColour(juce::Label::textColourId,studio::secondary);k.label.setFont(studio::font(13.0f,true));
        addAndMakeVisible(k.slider);addAndMakeVisible(k.label);k.slider.onValueChange=[this,i,members]{processor.update([this,i,members](State& s){s.pads[static_cast<size_t>(selected)].*members[i]=static_cast<float>(knobs[i].slider.getValue());});};
    }
    setResizable(true,true);setResizeLimits(1000,700,1800,1100);setSize(1200,760);timerCallback();startTimerHz(60);
}
Editor::~Editor(){stopTimer();exportMidi.removeMouseListener(this);setLookAndFeel(nullptr);}
void Editor::toggle(juce::TextButton& b,bool on){b.setToggleState(on,juce::dontSendNotification);}
void Editor::setMode(ChopMode mode,int count){processor.update([=](State& s){if(s.mode==ChopMode::beatKit)s.bank=0;s.mode=mode;s.count=count;});processor.rechop();}
void Editor::browse(){chooser=std::make_unique<juce::FileChooser>("Choose a sample",juce::File{},"*.wav;*.mp3");chooser->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,[safe=juce::Component::SafePointer<Editor>(this)](const juce::FileChooser& fc){if(safe && fc.getResult().existsAsFile())safe->processor.importFile(fc.getResult());});}
bool Editor::isInterestedInFileDrag(const juce::StringArray& files){return !files.isEmpty()&&(files[0].endsWithIgnoreCase(".wav")||files[0].endsWithIgnoreCase(".mp3"));}
void Editor::filesDropped(const juce::StringArray& files,int,int){if(isInterestedInFileDrag(files))processor.importFile(juce::File(files[0]));}
void Editor::selectPad(int pad){selected=juce::jlimit(0,63,pad);syncInspector();repaint();}
void Editor::syncInspector()
{
    const auto s=processor.snapshot();const auto& p=s->pads[static_cast<size_t>(selected)];
    const float values[]={p.pitch,p.fine,p.stretch,p.drive,p.cutoff,p.resonance,p.attack,p.release,p.gain,p.pan};
    for(size_t i=0;i<knobs.size();++i)if(!knobs[i].slider.isMouseButtonDown())knobs[i].slider.setValue(values[i],juce::dontSendNotification);
    filter.setSelectedId(p.filter+1,juce::dontSendNotification);choke.setSelectedId(p.choke+1,juce::dontSendNotification);routing.setSelectedId(p.output+1,juce::dontSendNotification);toggle(reverse,p.reverse);toggle(gate,p.gate);gate.setButtonText(p.gate?"Gate":"One-shot");
}

int Editor::previewSeekSample(const AudioSource& source) const
{
    const int length = source.audio.getNumSamples();
    const int sample = static_cast<int>(std::lround(previewPosition.getValue() * length));
    return juce::jlimit(0,std::max(0,length-1),sample);
}

void Editor::togglePreview()
{
    const auto state = processor.snapshot();
    const auto* source = state->focusedAudio();
    if (!source || processor.importing()) return;
    refreshPreviewSource(*state);

    if (!previewAwaitingReset && processor.previewPlaying() && processor.previewSource() == state->focus)
    {
        processor.pausePreview();
        return;
    }

    int start = previewSeekArmed ? previewSeekSample(*source) : 0;
    if (!previewAwaitingReset && !previewSeekArmed && processor.previewSource() == state->focus && processor.previewSample() >= 0)
        start = juce::jlimit(0,std::max(0,source->audio.getNumSamples()-1),processor.previewSample());
    processor.playPreview(state->focus,start);
    previewAwaitingReset = false;
    previewSeekArmed = false;
}

void Editor::seekPreview()
{
    const auto state = processor.snapshot();
    const auto* source = state->focusedAudio();
    if (!source || processor.importing()) return;
    // If the source changed during the gesture, discard the old timeline cue.
    if (refreshPreviewSource(*state)) return;

    if (!previewAwaitingReset && processor.previewPlaying() && processor.previewSource() == state->focus)
    {
        processor.playPreview(state->focus,previewSeekSample(*source));
        previewSeekArmed = false;
    }
    else
        previewSeekArmed = true;
}

bool Editor::refreshPreviewSource(const State& state)
{
    const auto* source = state.focusedAudio();
    const bool changed = previewFocus != state.focus || previewGeneration != state.sourceGeneration || previewFocusedAudio != source;
    if (changed)
    {
        // The processor invalidates playback when publishing a different source.
        // Do not issue another Stop here, because a new Play could already be queued.
        previewAwaitingReset = processor.previewSource() >= 0 && processor.previewSource() == state.focus;
        previewFocus = state.focus;
        previewGeneration = state.sourceGeneration;
        previewFocusedAudio = source;
        previewSeekArmed = false;
        previewPosition.setValue(0,juce::dontSendNotification);
    }
    if (processor.previewSample() < 0) previewAwaitingReset = false;
    return changed;
}

void Editor::syncPreview(const State& state)
{
    refreshPreviewSource(state);
    const auto* source = state.focusedAudio();
    const bool available = source && source->audio.getNumSamples() > 0;
    const bool hasPreview = available && !previewAwaitingReset && processor.previewSource() == state.focus && processor.previewSample() >= 0;
    const bool playing = hasPreview && processor.previewPlaying();
    const int length = available ? source->audio.getNumSamples() : 0;

    // A cue set while stopped or paused lives in the editor until Play is pressed.
    // Keep the slider under the mouse until the user releases it to seek.
    if (!previewDragging && !previewSeekArmed)
    {
        const double fraction = hasPreview ? static_cast<double>(processor.previewSample())/length : 0.0;
        previewPosition.setValue(juce::jlimit(0.0,1.0,fraction),juce::dontSendNotification);
    }

    previewPlay.setEnabled(available && !processor.importing());
    previewPosition.setEnabled(available && !processor.importing());
    previewStop.setEnabled(available);
    previewPlay.setButtonText(playing ? "Pause" : hasPreview ? "Resume full" : "Play full");
    toggle(previewPlay,playing);

    const auto status = !available ? "FULL AUDIO / NO FILE" : playing ? "FULL AUDIO / PLAYING"
                                        : hasPreview ? "FULL AUDIO / PAUSED" : "FULL AUDIO / READY";
    previewStatus.setText(status,juce::dontSendNotification);
    previewStatus.setColour(juce::Label::textColourId,playing ? studio::amber : studio::secondary);
    const auto readout = available ? sampleTime(static_cast<int>(previewPosition.getValue()*length),source->sampleRate)
                                     + " / " + sampleTime(length,source->sampleRate) : juce::String("0:00 / 0:00");
    previewTime.setText(readout,juce::dontSendNotification);
}

void Editor::timerCallback()
{
    processor.applyMidiLearn();auto s=processor.snapshot();
    if(s!=lastState){lastState=s;if(selected/16!=s->bank)selected=s->bank*16;bpm.setValue(s->bpm,juce::dontSendNotification);sensitivity.setValue(s->sensitivity,juce::dontSendNotification);gridCount.setSelectedId(s->mode==ChopMode::beatKit?16:s->count,juce::dontSendNotification);syncInspector();}
    if (timerTicks++ % 60 == 0) modelAvailable = stemEngineAvailable();
    split.setEnabled(s->source!=nullptr && !processor.importing() && (modelAvailable || processor.isSeparating()));
    split.setButtonText(processor.isSeparating()?"Cancel "+juce::String(static_cast<int>(processor.separationProgress()*100))+"%":"Split stems");
    const bool stemsReady = s->hasFullStems();
    beatKit.setEnabled(s->source && !processor.importing() && !processor.isSeparating() && (modelAvailable || stemsReady));
    toggle(beatKit,s->mode==ChopMode::beatKit);
    toggle(monoPads,s->monoPads);
    toggle(original,s->focus==0);
    for(size_t i=0;i<4;++i)
    {
        const bool available=s->stems[i]!=nullptr;
        stemFocus[i].setEnabled(available || (s->source && modelAvailable && !processor.importing() && !processor.isSeparating()));stemSolo[i].setEnabled(available);stemMute[i].setEnabled(available);stemLevel[i].setEnabled(available);
        toggle(stemFocus[i],s->focus==static_cast<int>(i+1));toggle(stemSolo[i],s->stemSolo[i]);toggle(stemMute[i],s->stemMute[i]);
        if(!stemLevel[i].isMouseButtonDown())stemLevel[i].setValue(s->stemVolume[i],juce::dontSendNotification);
        stemMeters[i] = std::max(processor.stemPeak(static_cast<int>(i)), stemMeters[i] * 0.87f);
    }
    meterLeft = std::max(processor.stereoLevel(0), meterLeft * 0.90f);
    meterRight = std::max(processor.stereoLevel(1), meterRight * 0.90f);
    scroll.getProperties().set("visibleFraction",1.0f/zoom);
    scroll.setEnabled(zoom > 1.0f);
    syncPreview(*s);
    toggle(sync,s->sync);toggle(level,s->fullLevel);toggle(learn,processor.learning()>=0);toggle(record,processor.isRecording());toggle(smart,s->mode==ChopMode::smart);toggle(grid,s->mode==ChopMode::grid);toggle(manual,s->mode==ChopMode::manual);toggle(snap,s->snap);for(int i=0;i<4;++i)toggle(banks[static_cast<size_t>(i)],s->bank==i);repaint();
}
void Editor::resized(){layoutControls();}
void Editor::layoutControls()
{
    const int w = getWidth(), h = getHeight();
    constexpr int margin = 14, gap = 11, headerY = 11, controlHeight = 30;
    const int brandWidth = juce::jlimit(179, 208, w * 17 / 100);
    const int rightBegin = w - margin - 201;
    open.setBounds(brandWidth + 14, headerY, 112, controlHeight);
    transportArea = {open.getRight()+9,headerY-3,365,controlHeight+6};
    auto transport = transportArea.reduced(4,3);
    bpm.setBounds(transport.removeFromLeft(151));transport.removeFromLeft(5);
    half.setBounds(transport.removeFromLeft(43));transport.removeFromLeft(5);
    twice.setBounds(transport.removeFromLeft(43));transport.removeFromLeft(5);
    sync.setBounds(transport);
    level.setBounds(rightBegin,headerY,91,controlHeight);
    learn.setBounds(rightBegin+98,headerY,103,controlHeight);

    const int topY = 65;
    const int lowerY = juce::jlimit(324, 480, static_cast<int>(h*0.47));
    const int sidebarWidth = juce::jlimit(167, 205, static_cast<int>(w*0.16));
    stemArea = {margin,topY,sidebarWidth,lowerY-topY-gap};
    auto sidebar = stemArea.reduced(9,8);
    split.setBounds(sidebar.removeFromTop(25));sidebar.removeFromTop(5);
    original.setBounds(sidebar.removeFromTop(25));sidebar.removeFromTop(6);
    controller.setBounds(sidebar.removeFromBottom(26));sidebar.removeFromBottom(4);
    preset.setBounds(sidebar.removeFromBottom(26));sidebar.removeFromBottom(5);
    for(size_t i=0;i<4;++i)
    {
        auto row = sidebar.removeFromTop(sidebar.getHeight()/static_cast<int>(4-i));
        row.removeFromBottom(3);
        auto upper = row.removeFromTop(std::min(19,row.getHeight()-9));
        stemMute[i].setBounds(upper.removeFromRight(21));upper.removeFromRight(3);
        stemSolo[i].setBounds(upper.removeFromRight(21));upper.removeFromRight(5);
        stemFocus[i].setBounds(upper.removeFromLeft(std::min(68,upper.getWidth()-20)));
        upper.removeFromLeft(4);
        stemMeterAreas[i]=upper.reduced(0,5);
        stemLevel[i].setBounds(row.reduced(1,0));
    }

    const int waveX = stemArea.getRight()+gap;
    const int waveWidth = w-margin-waveX;
    toolbarArea = {waveX,lowerY-gap-controlHeight,waveWidth,controlHeight};
    waveArea = {waveX,topY,waveWidth,toolbarArea.getY()-topY-7};
    waveHeader = waveArea.withHeight(31);
    auto headerControls = waveHeader.reduced(6,3);
    zoomIn.setBounds(headerControls.removeFromRight(28));headerControls.removeFromRight(5);
    zoomOut.setBounds(headerControls.removeFromRight(28));headerControls.removeFromRight(6);
    exportMidi.setBounds(headerControls.removeFromRight(88));headerControls.removeFromRight(6);
    record.setBounds(headerControls.removeFromRight(96));
    previewArea = {waveArea.getX()+6,waveHeader.getBottom()+3,waveArea.getWidth()-12,42};
    auto previewControls = previewArea.reduced(7,7);
    previewPlay.setBounds(previewControls.removeFromLeft(105));previewControls.removeFromLeft(6);
    previewStop.setBounds(previewControls.removeFromLeft(58));previewControls.removeFromLeft(11);
    previewStatus.setBounds(previewControls.removeFromLeft(135));previewControls.removeFromLeft(9);
    previewTime.setBounds(previewControls.removeFromRight(136));previewControls.removeFromRight(11);
    previewPosition.setBounds(previewControls);
    waveCanvas = waveArea.withY(previewArea.getBottom()+4).withBottom(waveArea.getBottom()-19).reduced(6,2);
    scroll.setBounds(waveArea.getX()+10,waveArea.getBottom()-18,waveArea.getWidth()-20,15);
    auto chop = toolbarArea;
    smart.setBounds(chop.removeFromLeft(100)); chop.removeFromLeft(5);
    grid.setBounds(chop.removeFromLeft(89)); chop.removeFromLeft(5);
    gridCount.setBounds(chop.removeFromLeft(61)); chop.removeFromLeft(5);
    manual.setBounds(chop.removeFromLeft(76)); chop.removeFromLeft(5);
    snap.setBounds(chop.removeFromLeft(87)); chop.removeFromLeft(5);
    rechop.setBounds(chop.removeFromLeft(76)); chop.removeFromLeft(5);
    beatKit.setBounds(chop.removeFromLeft(82)); chop.removeFromLeft(47);
    sensitivity.setBounds(chop.removeFromLeft(std::min(155,chop.getWidth())));

    const int padWidth = static_cast<int>((w-2*margin-gap)*0.48);
    padArea = {margin,lowerY,padWidth,h-lowerY-margin};
    inspectorArea = {padArea.getRight()+gap,lowerY,w-padArea.getRight()-gap-margin,padArea.getHeight()};
    auto bankRow = juce::Rectangle<int>(padArea.getX()+12,padArea.getY()+36,220,28);
    bankArea=bankRow.expanded(2);
    for(int i=0;i<4;++i) { banks[static_cast<size_t>(i)].setBounds(bankRow.removeFromLeft(49));bankRow.removeFromLeft(3); }
    monoPads.setBounds(bankArea.getRight()+10,padArea.getY()+36,100,28);
    auto padContent = padArea.reduced(12,11);
    padContent.removeFromTop(60);
    const int padGap=7;
    const int cellWidth=(padContent.getWidth()-3*padGap)/4;
    const int cellHeight=(padContent.getHeight()-3*padGap)/4;
    for(int i=0;i<16;++i)
        rectangles[static_cast<size_t>(i)]={padContent.getX()+(i%4)*(cellWidth+padGap),padContent.getY()+(3-i/4)*(cellHeight+padGap),cellWidth,cellHeight};

    inspectorHeader = inspectorArea.withHeight(43).reduced(12,5);
    auto inspectorControls = inspectorHeader;
    gate.setBounds(inspectorControls.removeFromRight(82));inspectorControls.removeFromRight(6);
    reverse.setBounds(inspectorControls.removeFromRight(74));inspectorControls.removeFromRight(9);
    inspectorControls.removeFromLeft(std::min(164,inspectorControls.getWidth()/2));
    inspectorMeter=inspectorControls.reduced(2,5);

    auto footer=inspectorArea.reduced(12,10);footer=footer.removeFromBottom(31);
    auto footerControls=footer;
    const int footerWidth=(footerControls.getWidth()-18)/4;
    filter.setBounds(footerControls.removeFromLeft(footerWidth));footerControls.removeFromLeft(6);
    choke.setBounds(footerControls.removeFromLeft(footerWidth));footerControls.removeFromLeft(6);
    routing.setBounds(footerControls.removeFromLeft(footerWidth));footerControls.removeFromLeft(6);
    exportAudio.setBounds(footerControls);

    auto knobGrid=inspectorArea.reduced(12,8);
    knobGrid.removeFromTop(40);
    knobGrid.setBottom(footer.getY()-7);
    const int knobColumn=knobGrid.getWidth()/5;
    const int knobRow=knobGrid.getHeight()/2;
    for(size_t i=0;i<knobs.size();++i)
    {
        auto cell=juce::Rectangle<int>(knobGrid.getX()+static_cast<int>(i%5)*knobColumn,
                                      knobGrid.getY()+static_cast<int>(i/5)*knobRow,knobColumn,knobRow).reduced(3,3);
        knobs[i].label.setBounds(cell.removeFromTop(20));
        knobs[i].slider.setBounds(cell);
    }
}

juce::Rectangle<int> Editor::waveformPlot() const { return waveCanvas.reduced(7,5); }

void Editor::paintMeter(juce::Graphics& g, juce::Rectangle<int> r, float value, juce::Colour colour, int segments) const
{
    if (r.isEmpty()) return;
    const float db = juce::Decibels::gainToDecibels(value, -54.0f);
    const int lit = juce::jlimit(0, segments, static_cast<int>(std::ceil((db+54.0f)/54.0f*segments)));
    const float step = static_cast<float>(r.getWidth()) / static_cast<float>(segments);
    for (int i=0;i<segments;++i)
    {
        g.setColour(i<lit ? colour.withAlpha(0.95f) : studio::edge.withAlpha(0.72f));
        g.fillRoundedRectangle(static_cast<float>(r.getX())+i*step,static_cast<float>(r.getY()),std::max(1.0f,step-1.4f),static_cast<float>(r.getHeight()),0.8f);
    }
}

void Editor::paint(juce::Graphics& g)
{
    const auto s=processor.snapshot();
    g.fillAll(studio::chassis);
    g.setColour(studio::well);g.fillRect(0,0,getWidth(),54);
    g.setColour(studio::edge);g.drawHorizontalLine(54,0.0f,static_cast<float>(getWidth()));
    const auto titleFont=studio::font(26,true);
    const int wordWidth=juce::GlyphArrangement::getStringWidthInt(titleFont,"CHOP")+5;
    text(g,"CHOP",{14,4,wordWidth,29},26,studio::ink,juce::Justification::centredLeft,true);
    text(g,"STATION",{14+wordWidth,4,116,29},26,studio::amber,juce::Justification::centredLeft,true);
    g.setColour(s->source?studio::amber:studio::muted);g.fillEllipse(15.0f,38.0f,6.0f,6.0f);
    text(g,"SAMPLE INSTRUMENT",{26,32,170,20},11.5f,studio::secondary);
    studio::surface(g,transportArea.toFloat(),studio::well,6.0f,true);

    studio::surface(g,stemArea.toFloat(),studio::well,8.0f);
    for(size_t i=0;i<4;++i)paintMeter(g,stemMeterAreas[i],stemMeters[i],studio::stemColours[i+1],4);
    studio::surface(g,waveArea.toFloat(),studio::well,8.0f,true);
    const int headerEnd=record.getX()-9;
    const int keyWidth=65;
    juce::String waveTitle = s->source ? s->source->name + " / " + (s->focus>0?juce::String(stemNames[s->focus-1]):"Original mix") : processor.statusText();
    if (s->source && s->focus>0 && s->focusedAudio() && s->focusedAudio()->audio.getNumSamples()!=s->source->audio.getNumSamples())
        waveTitle = juce::String(stemNames[s->focus-1]) + " / AI excerpt " + sampleTime(s->stemOffset,s->source->sampleRate) + "–" + sampleTime(s->stemOffset+s->focusedAudio()->audio.getNumSamples(),s->source->sampleRate) + " / " + s->source->name;
    const auto operationStatus = processor.statusText();
    if (processor.importing()) waveTitle = operationStatus;
    else if (processor.isSeparating()) waveTitle = operationStatus + " / " + juce::String(static_cast<int>(processor.separationProgress()*100)) + "%";
    else if (operationStatus.startsWith("Stem separation failed") || operationStatus.startsWith("Import failed") || operationStatus.startsWith("Preset restore failed")) waveTitle = operationStatus;
    text(g,waveTitle,
         {waveHeader.getX()+10,waveHeader.getY(),std::max(8,headerEnd-keyWidth-waveHeader.getX()-16),waveHeader.getHeight()},13.5f,studio::secondary);
    text(g,s->focusedAudio()?s->focusedAudio()->key:"--",{headerEnd-keyWidth,waveHeader.getY(),keyWidth,waveHeader.getHeight()},13,studio::amber,juce::Justification::centredRight,false,true);
    g.setColour(studio::edge.withAlpha(0.8f));g.drawHorizontalLine(waveHeader.getBottom(),static_cast<float>(waveArea.getX()+5),static_cast<float>(waveArea.getRight()-5));
    studio::surface(g,previewArea.toFloat(),studio::raised,6.0f);
    paintWaveform(g,*s);
    text(g,"SENS",{sensitivity.getX()-40,sensitivity.getY(),36,30},11.5f,studio::secondary,juce::Justification::centred);

    studio::surface(g,padArea.toFloat(),studio::well,8.0f);
    text(g,s->mode==ChopMode::beatKit?"BEAT KIT / "+juce::String(stemNames[s->bank]):"PAD BANK",{padArea.getX()+12,padArea.getY()+6,padArea.getWidth()-24,25},16,studio::ink,juce::Justification::centredLeft,true);
    studio::surface(g,bankArea.toFloat(),studio::chassis,6.0f,true);
    paintPads(g,*s);

    studio::surface(g,inspectorArea.toFloat(),studio::well,8.0f);
    const auto& selectedPad=s->pads[static_cast<size_t>(selected)];
    const auto padText="PAD "+juce::String(selected%16+1).paddedLeft('0',2)+" / "+juce::String::charToString(static_cast<juce::juce_wchar>('A'+selected/16));
    text(g,padText,{inspectorHeader.getX(),inspectorHeader.getY(),103,inspectorHeader.getHeight()},15.5f,studio::ink,juce::Justification::centredLeft,true,true);
    text(g,selectedPad.source>0?juce::String(stemNames[selectedPad.source-1]):"Mix",{inspectorHeader.getX()+107,inspectorHeader.getY(),54,inspectorHeader.getHeight()},13,studio::stemColours[static_cast<size_t>(selectedPad.source)]);
    if(inspectorMeter.getWidth()>20)
    {
        auto meter=inspectorMeter;
        auto left=meter.removeFromTop(meter.getHeight()/2).reduced(0,2);meter.reduce(0,2);
        text(g,"L",left.removeFromLeft(11),9,studio::secondary,juce::Justification::centred,false,true);
        text(g,"R",meter.removeFromLeft(11),9,studio::secondary,juce::Justification::centred,false,true);
        paintMeter(g,left,meterLeft,studio::amber,20);
        paintMeter(g,meter,meterRight,studio::amber,20);
    }
    g.setColour(studio::edge);g.drawHorizontalLine(inspectorHeader.getBottom()+4,static_cast<float>(inspectorArea.getX()+12),static_cast<float>(inspectorArea.getRight()-12));
}
void Editor::paintWaveform(juce::Graphics& g,const State& s)
{
    studio::surface(g,waveCanvas.toFloat(),studio::chassis,5.0f,true);
    const auto inner=waveformPlot();
    if(inner.isEmpty())return;
    if(!s.focusedAudio())
    {
        text(g,"Drop WAV or MP3 here",inner.withHeight(inner.getHeight()-22),19.0f,studio::secondary,juce::Justification::centred,true);
        text(g,"or choose Import audio",inner.translated(0,20),11.5f,studio::muted,juce::Justification::centred);
        return;
    }
    const double visible=1.0/zoom,offset=scroll.getValue()*(1-visible);
    const auto& a=*s.focusedAudio();
    const int n=a.audio.getNumSamples();if(n<=0)return;
    const auto plot=inner.withBottom(inner.getBottom()-15);
    const float mid=static_cast<float>(plot.getCentreY()),height=plot.getHeight()*0.39f;
    const auto colour=studio::stemColours[static_cast<size_t>(s.focus)];
    auto xFor=[&](int sample){return inner.getX()+static_cast<float>((static_cast<double>(sample)/n-offset)/visible*inner.getWidth());};
    const int fullSample=processor.previewSample();
    const bool hasPreview=!previewAwaitingReset && processor.previewSource()==s.focus && fullSample>=0;
    const bool auditioning=hasPreview && processor.previewPlaying();
    g.saveState();g.reduceClipRegion(inner);

    // The grid is in the display, not in the control header or the scroll strip.
    for(int i=0;i<=32;++i)
    {
        const int x=inner.getX()+i*inner.getWidth()/32;
        g.setColour(studio::edge.withAlpha(i%4==0?0.55f:0.22f));
        g.drawVerticalLine(x,static_cast<float>(plot.getY()),static_cast<float>(plot.getBottom()));
    }
    for(int i=1;i<6;++i)
    {
        const int y=plot.getY()+i*plot.getHeight()/6;
        g.setColour(studio::edge.withAlpha(i==3?0.5f:0.18f));
        g.drawHorizontalLine(y,static_cast<float>(inner.getX()),static_cast<float>(inner.getRight()));
    }

    const auto& chosen=s.pads[static_cast<size_t>(selected)];
    if(chosen.source==s.focus&&chosen.end>chosen.start)
    {
        const float start=juce::jlimit(static_cast<float>(inner.getX()),static_cast<float>(inner.getRight()),xFor(chosen.start));
        const float end=juce::jlimit(start,static_cast<float>(inner.getRight()),xFor(chosen.end));
        g.setColour(colour.withAlpha(auditioning?0.035f:0.095f));
        g.fillRect(start,static_cast<float>(plot.getY()),end-start,static_cast<float>(plot.getHeight()));
    }

    if(hasPreview && !previewDragging && !previewSeekArmed)
    {
        const float end=juce::jlimit(static_cast<float>(plot.getX()),static_cast<float>(plot.getRight()),xFor(fullSample));
        g.setColour(studio::amber.withAlpha(0.075f));
        g.fillRect(static_cast<float>(plot.getX()),static_cast<float>(plot.getY()),end-plot.getX(),static_cast<float>(plot.getHeight()));
    }

    // Peak data belongs to the source. Scaling the view has no effect on playback gain.
    const float normal=std::max(0.025f,sourcePeak(a));
    juce::Path envelope;
    envelope.startNewSubPath(static_cast<float>(inner.getX()),mid);
    for(int px=0;px<inner.getWidth();++px)
    {
        const auto magnitude=peakAt(a,offset+visible*px/inner.getWidth());
        envelope.lineTo(static_cast<float>(inner.getX()+px),mid-juce::jlimit(0.f,1.f,magnitude/normal)*height);
    }
    for(int px=inner.getWidth()-1;px>=0;--px)
    {
        const auto magnitude=peakAt(a,offset+visible*px/inner.getWidth());
        envelope.lineTo(static_cast<float>(inner.getX()+px),mid+juce::jlimit(0.f,1.f,magnitude/normal)*height);
    }
    envelope.closeSubPath();
    juce::ColourGradient waveFill(colour.withAlpha(0.90f),static_cast<float>(plot.getX()),static_cast<float>(plot.getY()),colour.withAlpha(0.38f),static_cast<float>(plot.getX()),mid,false);
    waveFill.addColour(0.5,colour.withAlpha(0.52f));
    g.setGradientFill(waveFill);g.fillPath(envelope);
    g.setColour(colour.withAlpha(0.9f));g.strokePath(envelope,juce::PathStrokeType(0.55f));
    g.setColour(colour.withAlpha(0.52f));g.drawHorizontalLine(static_cast<int>(mid),static_cast<float>(inner.getX()),static_cast<float>(inner.getRight()));

    // Marker flags are clipped inside the waveform canvas. At dense grid resolutions
    // keep all marker lines but suppress colliding labels, except for the selected slice.
    for(int i=0;i<64;++i)
    {
        const auto& p=s.pads[static_cast<size_t>(i)];
        if(p.end<=p.start||p.source!=s.focus)continue;
        const float x=xFor(p.start);
        if(x<float(inner.getX())||x>=float(inner.getRight()))continue;
        const bool selectedMarker=i==selected;
        const auto markerColour=selectedMarker?studio::white:colour;
        g.setColour(markerColour.withAlpha(auditioning ? (selectedMarker?0.62f:0.38f) : (selectedMarker?0.96f:0.72f)));
        g.drawVerticalLine(static_cast<int>(x),static_cast<float>(plot.getY()),static_cast<float>(plot.getBottom()));
        if(auditioning&&!selectedMarker)continue;
        if(!selectedMarker&&xFor(p.end)-x<21.0f)continue;
        const int flagX=juce::jlimit(inner.getX(),inner.getRight()-21,static_cast<int>(x));
        const float y=static_cast<float>(inner.getY()+2);
        juce::Path flag;
        flag.startNewSubPath(static_cast<float>(flagX),y);
        flag.lineTo(static_cast<float>(flagX+21),y);
        flag.lineTo(static_cast<float>(flagX+21),y+11.0f);
        flag.lineTo(static_cast<float>(flagX),y+17.0f);
        flag.closeSubPath();
        g.setColour(markerColour);g.fillPath(flag);
        text(g,juce::String(s.mode==ChopMode::beatKit?i%16+1:i+1),{flagX,static_cast<int>(y),21,13},11,studio::chassis,juce::Justification::centred,true,true);
    }
    const bool showPreviewCue=hasPreview || previewSeekArmed || previewDragging;
    const int play=showPreviewCue ? (previewSeekArmed || previewDragging ? previewSeekSample(a) : fullSample) : processor.playhead();
    if(play>=0&&(showPreviewCue || processor.playheadSource()==s.focus))
    {
        const float x=xFor(play);
        if(x>=plot.getX()&&x<plot.getRight())
        {
            g.setColour(showPreviewCue?studio::white:studio::amber);
            if(showPreviewCue)
            {
                g.drawLine(x,static_cast<float>(plot.getY()),x,static_cast<float>(plot.getBottom()),1.7f);
                juce::Path pointer;
                pointer.addTriangle(x-4.0f,static_cast<float>(plot.getBottom()),x+4.0f,static_cast<float>(plot.getBottom()),x,static_cast<float>(plot.getBottom()-6));
                g.fillPath(pointer);
            }
            else g.drawVerticalLine(static_cast<int>(x),static_cast<float>(plot.getY()),static_cast<float>(plot.getBottom()));
        }
    }
    // Keep timeline positions readable when zooming and while previewing an unchopped source.
    g.setColour(studio::edge.withAlpha(0.8f));
    g.drawHorizontalLine(plot.getBottom(),static_cast<float>(plot.getX()),static_cast<float>(plot.getRight()));
    for(int i=0;i<=4;++i)
    {
        const int x=plot.getX()+i*plot.getWidth()/4;
        const int sample=juce::jlimit(0,n,static_cast<int>(std::lround((offset+visible*i/4.0)*n)));
        const int labelWidth=65;
        const int labelX=juce::jlimit(plot.getX(),plot.getRight()-labelWidth,x-labelWidth/2);
        const auto alignment=i==0?juce::Justification::centredLeft:i==4?juce::Justification::centredRight:juce::Justification::centred;
        text(g,sampleTime(sample,a.sampleRate,visible*n/a.sampleRate<5.0),{labelX,plot.getBottom()+1,labelWidth,13},10.5f,studio::secondary,alignment,false,true);
    }
    g.restoreState();
}
void Editor::paintPads(juce::Graphics& g,const State& s)
{
    for(int i=0;i<16;++i)
    {
        const int id=s.bank*16+i;
        const auto& p=s.pads[static_cast<size_t>(id)];
        const auto hitArea=rectangles[static_cast<size_t>(i)];
        const bool active=processor.padActive(id);
        const bool isSelected=id==selected, isHovered=id==hovered, isPressed=id==pressed;
        const auto colour=studio::stemColours[static_cast<size_t>(juce::jlimit(0,4,p.source))];
        const auto* source=s.audioFor(p.source);
        const bool hasAudio=source&&p.end>p.start&&!source->peaks.empty();
        const float maxPeak=hasAudio?slicePeak(*source,p):0.0f;
        const float fullPeak=hasAudio?sourcePeak(*source):0.0f;
        const bool low=hasAudio&&maxPeak<std::max(0.005f,fullPeak*0.035f);
        auto r=hitArea.toFloat();
        if(isPressed)r=r.reduced(r.getWidth()*0.01f,r.getHeight()*0.01f);
        g.setColour(juce::Colours::black.withAlpha(0.5f));g.fillRoundedRectangle(r.translated(0,1.8f),8);
        auto base=studio::raised;
        if(isHovered)base=base.brighter(0.13f);
        if(active)base=base.interpolatedWith(colour,0.17f);
        if(isPressed)base=base.darker(0.09f);
        if(!hasAudio)base=base.interpolatedWith(studio::well,0.38f);
        studio::surface(g,r,base,8.0f);
        if((!hasAudio||low)&&!isSelected&&!active)
        {
            juce::Path outline, dashedOutline;
            outline.addRoundedRectangle(r.reduced(2.1f),6.0f);
            const float dashes[]={3.5f,3.5f};
            juce::PathStrokeType(0.8f).createDashedStroke(dashedOutline,outline,dashes,2);
            g.setColour(studio::muted.withAlpha(0.48f));g.fillPath(dashedOutline);
        }
        if(isSelected||active)
        {
            const auto ring=isSelected?studio::white:colour;
            g.setColour(ring.withAlpha(isSelected?0.075f:0.12f));g.drawRoundedRectangle(r.expanded(1.0f),8.5f,2.4f);
            g.setColour(ring);g.drawRoundedRectangle(r.reduced(0.9f),7.0f,isSelected?2.0f:1.2f);
        }
        auto ri=r.toNearestInt();
        auto heading=ri.removeFromTop(24).reduced(9,1);
        text(g,juce::String(i+1).paddedLeft('0',2),heading,16,isSelected?studio::white:studio::ink,juce::Justification::centredLeft,true,true);
        text(g,juce::MidiMessage::getMidiNoteName(p.note,true,true,3),heading,13,studio::secondary,juce::Justification::centredRight,false,true);
        auto mini=r.toNearestInt().reduced(11,6);mini.removeFromTop(22);mini.removeFromBottom(p.choke>0?13:5);
        if(p.choke>0)text(g,"G"+juce::String(p.choke),r.toNearestInt().withY(r.toNearestInt().getBottom()-18).withHeight(15).reduced(9,0),10,colour,juce::Justification::centredLeft,false,true);
        if(!hasAudio||low)
        {
            juce::Path dash;
            const float dashY=static_cast<float>(mini.getCentreY());
            dash.startNewSubPath(static_cast<float>(mini.getX()),dashY);dash.lineTo(static_cast<float>(mini.getRight()),dashY);
            juce::Path dashed;
            const float lengths[]={4.0f,4.0f};
            juce::PathStrokeType(0.9f).createDashedStroke(dashed,dash,lengths,2);
            g.setColour(studio::muted.withAlpha(0.8f));g.fillPath(dashed);
            const auto label=hasAudio?"LOW LEVEL":"EMPTY";
            auto labelArea=mini.withHeight(16).withCentre(mini.getCentre());
            g.setColour(base);g.fillRect(labelArea.withSizeKeepingCentre(hasAudio?68:50,16));
            text(g,label,labelArea,10.5f,studio::muted,juce::Justification::centred,true);
        }
        else if(!mini.isEmpty())
        {
            const float normal=std::max(0.008f,fullPeak);
            const float middle=static_cast<float>(mini.getCentreY());
            const float amplitude=std::max(2.0f,mini.getHeight()*0.44f);
            const int n=source->audio.getNumSamples();
            g.setColour(colour.withAlpha(0.88f));
            for(int k=0;k<mini.getWidth();++k)
            {
                const double sample=p.start+static_cast<double>(p.end-p.start)*k/std::max(1,mini.getWidth());
                const float v=juce::jlimit(0.f,1.f,peakAt(*source,sample/n)/normal)*amplitude;
                g.drawVerticalLine(mini.getX()+k,middle-std::max(0.35f,v),middle+std::max(0.35f,v));
            }
        }
    }
}
int Editor::hitPad(juce::Point<int> p)const{for(int i=0;i<16;++i)if(rectangles[static_cast<size_t>(i)].contains(p))return processor.snapshot()->bank*16+i;return -1;}
void Editor::mouseDown(const juce::MouseEvent& e)
{
    if (e.eventComponent == &exportMidi) { exporting = false; return; }
    const auto s = processor.snapshot();
    const int pad = hitPad(e.getPosition());
    if (pad >= 0)
    {
        selectPad(pad);
        if (e.mods.isPopupMenu())
        {
            juce::PopupMenu menu;menu.addItem(1,"Learn MIDI note");menu.addSeparator();menu.addItem(10,"Original mix",s->source!=nullptr);
            for(int i=0;i<4;++i)menu.addItem(11+i,stemNames[i],s->stems[static_cast<size_t>(i)]!=nullptr);
            menu.showMenuAsync({},[safe=juce::Component::SafePointer<Editor>(this),pad](int result){
                if(!safe)return;
                if(result==1)safe->processor.learn(pad);
                else if(result>=10&&result<=14)safe->processor.update([pad,result](State& state){const int source=result-10;if(const auto* audio=state.audioFor(source)){auto& p=state.pads[static_cast<size_t>(pad)];const int shift=(p.source>0?state.stemOffset:0)-(source>0?state.stemOffset:0);p.start=juce::jlimit(0,audio->audio.getNumSamples(),p.start+shift);p.end=juce::jlimit(p.start,audio->audio.getNumSamples(),p.end+shift);p.source=source;}});
            });
            return;
        }
        pressed = pad; exporting = false; processor.triggerPad(pad, true); repaint(padArea); return;
    }
    if (!waveCanvas.contains(e.getPosition())) return;
    if (!s->focusedAudio()) { browse(); return; }
    const auto inner = waveformPlot();
    const double visible = 1.0 / zoom, offset = scroll.getValue() * (1 - visible);
    for (int i = s->mode==ChopMode::beatKit?0:1; i < 64; ++i)
    {
        const auto& p = s->pads[static_cast<size_t>(i)];
        if (p.end <= p.start || p.source!=s->focus) continue;
        const int x = inner.getX() + static_cast<int>((static_cast<double>(p.start) / s->focusedAudio()->audio.getNumSamples() - offset) / visible * inner.getWidth());
        if (std::abs(e.x - x) < 7) { marker = i; break; }
    }
    if (e.mods.isPopupMenu())
    {
        const int sample = static_cast<int>((offset + visible * (e.x - inner.getX()) / inner.getWidth()) * s->focusedAudio()->audio.getNumSamples());
        juce::PopupMenu menu;
        menu.addItem(1,"Add slice marker",marker < 0 && s->count < 64 && s->mode!=ChopMode::beatKit);
        menu.addItem(2,s->mode==ChopMode::beatKit?"Clear sample":"Delete slice marker",s->mode==ChopMode::beatKit?marker>=0:marker>0);
        const int target = marker; marker = -1;
        menu.showMenuAsync({}, [safe = juce::Component::SafePointer<Editor>(this), sample, target](int result) {
            if (!safe) return;
            if (result == 1) safe->processor.addBoundary(sample);
            if (result == 2) safe->processor.removeBoundary(target);
        });
    }
}
void Editor::mouseDrag(const juce::MouseEvent& e)
{
    if (e.eventComponent == &exportMidi)
    {
        if (!exporting && e.getDistanceFromDragStart() > 6)
        {
            exporting = true;
            auto f = processor.exportMidi();
            if (f.existsAsFile()) performExternalDragDropOfFiles({f.getFullPathName()}, false, &exportMidi);
            else juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Export MIDI", "Record a performance, stop recording, then drag it to your DAW. Check available storage if the export still fails.", "OK", this);
        }
        return;
    }
    if (marker >= 0)
    {
        const auto s = processor.snapshot(); if (!s->focusedAudio()) return;
        const auto inner = waveformPlot();
        const double visible = 1.0 / zoom, offset = scroll.getValue() * (1 - visible);
        const int sample = static_cast<int>((offset + visible * (e.x - inner.getX()) / inner.getWidth()) * s->focusedAudio()->audio.getNumSamples());
        processor.moveBoundary(marker, sample);
    }
    else if (pressed >= 0 && !exporting && e.mods.isShiftDown() && e.getDistanceFromDragStart() > 10)
    {
        exporting = true;
        auto f = processor.exportPad(pressed);
        if (f.existsAsFile()) performExternalDragDropOfFiles({f.getFullPathName()}, false, this);
        else
        {
            processor.triggerPad(pressed, false);
            pressed = -1;
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Export WAV", "No WAV slice could be exported. Select a populated pad and check available storage.", "OK", this);
        }
    }
}
void Editor::mouseMove(const juce::MouseEvent& e)
{
    const int hit=hitPad(e.getPosition());
    if(hit==hovered)return;
    hovered=hit;
    setMouseCursor(hit>=0?juce::MouseCursor::PointingHandCursor:juce::MouseCursor::NormalCursor);
    repaint(padArea);
}
void Editor::mouseExit(const juce::MouseEvent&){hovered=-1;setMouseCursor(juce::MouseCursor::NormalCursor);repaint(padArea);}
void Editor::mouseUp(const juce::MouseEvent&){if(pressed>=0)processor.triggerPad(pressed,false);pressed=-1;marker=-1;exporting=false;repaint(padArea);}
}
