#include "Editor.h"
#include <cmath>
#include <limits>

namespace chop
{
namespace
{
const auto background = juce::Colour(0xff121214), panel = juce::Colour(0xff1b1b1f), border = juce::Colour(0xff33333b), ink = juce::Colour(0xffe8e7e4), muted = juce::Colour(0xff97979e), accent = juce::Colour(0xffe99a4e);
const std::array<juce::Colour,5> stemColours {accent,juce::Colour(0xffe67e22),juce::Colour(0xff3b82f6),juce::Colour(0xff10b981),juce::Colour(0xffef4444)};
constexpr const char* stemNames[] = {"Drums","Bass","Vocals","Other"};
void text(juce::Graphics& g, juce::String str, juce::Rectangle<int> r, float size, juce::Colour colour, int flags = juce::Justification::centredLeft)
{
    g.setColour(colour); g.setFont(juce::Font(juce::FontOptions(size))); g.drawFittedText(str, r, flags, 1);
}
}
Editor::Editor(Processor& p) : AudioProcessorEditor(p), processor(p)
{
    theme.setColour(juce::TextButton::buttonColourId, panel.brighter(0.07f));
    theme.setColour(juce::TextButton::buttonOnColourId, accent.withAlpha(0.85f));
    theme.setColour(juce::TextButton::textColourOffId, ink);
    theme.setColour(juce::TextButton::textColourOnId, background);
    theme.setColour(juce::Slider::rotarySliderFillColourId, accent);
    theme.setColour(juce::Slider::rotarySliderOutlineColourId, border);
    theme.setColour(juce::Slider::thumbColourId, accent);
    theme.setColour(juce::Slider::trackColourId, accent);
    theme.setColour(juce::Slider::textBoxTextColourId, ink);
    theme.setColour(juce::Slider::textBoxOutlineColourId, border);
    theme.setColour(juce::ComboBox::backgroundColourId, panel.brighter(0.05f));
    theme.setColour(juce::ComboBox::outlineColourId, border);
    theme.setColour(juce::ComboBox::textColourId, ink);
    setLookAndFeel(&theme);
    for (auto* c : {&open,&half,&twice,&sync,&level,&learn,&smart,&grid,&manual,&snap,&rechop,&zoomOut,&zoomIn,&reverse,&gate,&exportAudio,&record,&exportMidi,&preset,&split,&original}) addAndMakeVisible(*c);
    split.onClick=[this]{if(processor.isSeparating())processor.cancelSeparation();else processor.separateStems();};
    original.onClick=[this]{processor.update([](State& s){s.focus=0;});};
    for(size_t i=0;i<4;++i)
    {
        auto& f=stemFocus[i];auto& solo=stemSolo[i];auto& mute=stemMute[i];auto& volume=stemLevel[i];
        f.setButtonText(stemNames[i]);f.setColour(juce::TextButton::buttonOnColourId,stemColours[i+1]);f.setColour(juce::TextButton::textColourOffId,stemColours[i+1]);
        solo.setButtonText("S");mute.setButtonText("M");
        for(auto* button:{&f,&solo,&mute})addAndMakeVisible(*button);
        volume.setRange(0,1.5,0.01);volume.setTextBoxStyle(juce::Slider::NoTextBox,true,0,0);volume.setColour(juce::Slider::trackColourId,stemColours[i+1]);addAndMakeVisible(volume);
        f.onClick=[this,i]{processor.update([i](State& s){if(s.stems[i])s.focus=static_cast<int>(i+1);});};
        solo.onClick=[this,i]{processor.update([i](State& s){s.stemSolo[i]=!s.stemSolo[i];});};
        mute.onClick=[this,i]{processor.update([i](State& s){s.stemMute[i]=!s.stemMute[i];});};
        volume.onValueChange=[this,i]{processor.update([this,i](State& s){s.stemVolume[i]=static_cast<float>(stemLevel[i].getValue());});};
    }
    for (int i=0;i<4;++i) { auto& b = banks[static_cast<size_t>(i)]; b.setButtonText(juce::String::charToString(static_cast<juce::juce_wchar>('A'+i))); addAndMakeVisible(b); b.onClick = [this,i] { processor.update([i](State& s){s.bank=i;}); selectPad(i*16); }; }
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
                juce::MemoryBlock bytes;
                if(saving){safe->processor.getStateInformation(bytes);fc.getResult().withFileExtension("chop").replaceWithData(bytes.getData(),bytes.getSize());}
                else if(fc.getResult().loadFileAsData(bytes)&&bytes.getSize()<=static_cast<size_t>(std::numeric_limits<int>::max()))safe->processor.setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
            });
        });
    };
    sync.onClick=[this]{processor.update([](State& s){s.sync=!s.sync;});}; level.onClick=[this]{processor.update([](State& s){s.fullLevel=!s.fullLevel;});};
    learn.onClick=[this]{processor.learn(processor.learning() >= 0 ? -1 : selected);};
    smart.onClick=[this]{setMode(ChopMode::smart);}; grid.onClick=[this]{setMode(ChopMode::grid, gridCount.getSelectedId());}; manual.onClick=[this]{processor.update([](State& s){s.mode=ChopMode::manual;});};
    snap.onClick=[this]{processor.update([](State& s){s.snap=!s.snap;});}; rechop.onClick=[this]{processor.rechop();};
    zoomOut.onClick=[this]{zoom=std::max(1.0f,zoom/2);repaint();}; zoomIn.onClick=[this]{zoom=std::min(16.0f,zoom*2);repaint();};
    reverse.onClick=[this]{processor.update([this](State& s){auto& q=s.pads[static_cast<size_t>(selected)];q.reverse=!q.reverse;});};
    gate.onClick=[this]{processor.update([this](State& s){auto& q=s.pads[static_cast<size_t>(selected)];q.gate=!q.gate;});};
    exportAudio.onClick=[this]{auto f=processor.exportPad(selected); if(f.existsAsFile()) juce::DragAndDropContainer::performExternalDragDropOfFiles({f.getFullPathName()},false,this);};
    record.onClick=[this]{processor.setRecording(!processor.isRecording());};
    exportMidi.addMouseListener(this,false);
    for (int n : {4,8,16,32}) gridCount.addItem(juce::String(n),n);
    gridCount.setSelectedId(16); gridCount.onChange=[this]{if(processor.snapshot()->mode==ChopMode::grid)setMode(ChopMode::grid,gridCount.getSelectedId());};
    filter.addItemList({"Filter off","Low pass","High pass"},1); filter.onChange=[this]{processor.update([this](State& s){s.pads[static_cast<size_t>(selected)].filter=filter.getSelectedId()-1;});};
    choke.addItemList({"Choke off","Group 1","Group 2","Group 3","Group 4"},1); choke.onChange=[this]{processor.update([this](State& s){s.pads[static_cast<size_t>(selected)].choke=choke.getSelectedId()-1;});};
    routing.addItemList({"Master","Out 3-4","Out 5-6","Out 7-8","Out 9-10","Out 11-12","Out 13-14","Out 15-16"},1);routing.onChange=[this]{processor.update([this](State& s){s.pads[static_cast<size_t>(selected)].output=routing.getSelectedId()-1;});};
    controller.addItemList({"Generic GM","Akai MPD/MPK","Maschine","Launchpad","BeatStep"},1);controller.setSelectedId(1);controller.onChange=[this]{const int preset=controller.getSelectedId();processor.update([preset](State& s){for(int i=0;i<64;++i){const int local=i%16;const int note=preset==4 ? 11+(local/4)*10+(local%4) : preset==5 ? 36+(3-local/4)*4+local%4 : 36+local;s.pads[static_cast<size_t>(i)].note=note;}});};
    for(auto* c:{&gridCount,&filter,&choke,&routing,&controller})addAndMakeVisible(*c);
    bpm.setRange(30,300,0.1); bpm.setSliderStyle(juce::Slider::IncDecButtons); bpm.setTextBoxStyle(juce::Slider::TextBoxLeft,false,62,28); bpm.setTextValueSuffix(" BPM"); bpm.onValueChange=[this]{processor.update([this](State& s){s.bpm=bpm.getValue();});};
    sensitivity.setRange(0,1,0.01); sensitivity.setTextBoxStyle(juce::Slider::NoTextBox,true,0,0); sensitivity.onValueChange=[this]{processor.update([this](State& s){s.sensitivity=static_cast<float>(sensitivity.getValue());});};
    scroll.setRange(0,1,0.001);scroll.setTextBoxStyle(juce::Slider::NoTextBox,true,0,0);scroll.onValueChange=[this]{repaint();};
    for(auto* c:{&bpm,&sensitivity,&scroll})addAndMakeVisible(*c);
    const std::array<const char*,10> titles {"PITCH","FINE","STRETCH","DRIVE","CUTOFF","RESONANCE","ATTACK","RELEASE","VOLUME","PAN"};
    const std::array<double,10> low {-12,-100,0.5,0,20,0.1,0.002,0.002,0,-1}, high {12,100,2,1,20000,2,0.25,0.5,1.5,1};
    const std::array<float Pad::*,10> members {&Pad::pitch,&Pad::fine,&Pad::stretch,&Pad::drive,&Pad::cutoff,&Pad::resonance,&Pad::attack,&Pad::release,&Pad::gain,&Pad::pan};
    for (size_t i=0;i<knobs.size();++i)
    {
        auto& k=knobs[i];k.slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);k.slider.setTextBoxStyle(juce::Slider::TextBoxBelow,false,62,19);k.slider.setRange(low[i],high[i], i==0?1:0.001); k.slider.setNumDecimalPlacesToDisplay(i==6||i==7?3: i==4||i==1?0:2);
        if(i==4)k.slider.setSkewFactorFromMidPoint(1500);
        k.label.setText(titles[i],juce::dontSendNotification);k.label.setJustificationType(juce::Justification::centred);k.label.setColour(juce::Label::textColourId,muted);k.label.setFont(juce::Font(juce::FontOptions(11.0f)));
        addAndMakeVisible(k.slider);addAndMakeVisible(k.label);k.slider.onValueChange=[this,i,members]{processor.update([this,i,members](State& s){s.pads[static_cast<size_t>(selected)].*members[i]=static_cast<float>(knobs[i].slider.getValue());});};
    }
    setResizable(true,true);setResizeLimits(1000,700,1800,1100);setSize(1200,760);timerCallback();startTimerHz(30);
}
Editor::~Editor(){stopTimer();exportMidi.removeMouseListener(this);setLookAndFeel(nullptr);}
void Editor::toggle(juce::TextButton& b,bool on){b.setToggleState(on,juce::dontSendNotification);}
void Editor::setMode(ChopMode mode,int count){processor.update([=](State& s){s.mode=mode;s.count=count;});processor.rechop();}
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
void Editor::timerCallback()
{
    processor.applyMidiLearn();auto s=processor.snapshot();
    if(s!=lastState){lastState=s;if(selected/16!=s->bank)selected=s->bank*16;bpm.setValue(s->bpm,juce::dontSendNotification);sensitivity.setValue(s->sensitivity,juce::dontSendNotification);gridCount.setSelectedId(s->count,juce::dontSendNotification);syncInspector();}
    split.setEnabled(s->source!=nullptr && !processor.importing() && (stemEngineAvailable() || processor.isSeparating()));
    split.setButtonText(processor.isSeparating()?"Cancel "+juce::String(static_cast<int>(processor.separationProgress()*100))+"%":"Split stems");
    toggle(original,s->focus==0);
    for(size_t i=0;i<4;++i)
    {
        const bool available=s->stems[i]!=nullptr;
        stemFocus[i].setEnabled(available);stemSolo[i].setEnabled(available);stemMute[i].setEnabled(available);stemLevel[i].setEnabled(available);
        toggle(stemFocus[i],s->focus==static_cast<int>(i+1));toggle(stemSolo[i],s->stemSolo[i]);toggle(stemMute[i],s->stemMute[i]);
        if(!stemLevel[i].isMouseButtonDown())stemLevel[i].setValue(s->stemVolume[i],juce::dontSendNotification);
    }
    toggle(sync,s->sync);toggle(level,s->fullLevel);toggle(learn,processor.learning()>=0);toggle(record,processor.isRecording());toggle(smart,s->mode==ChopMode::smart);toggle(grid,s->mode==ChopMode::grid);toggle(manual,s->mode==ChopMode::manual);toggle(snap,s->snap);for(int i=0;i<4;++i)toggle(banks[static_cast<size_t>(i)],s->bank==i);repaint();
}
void Editor::resized(){layoutControls();}
void Editor::layoutControls()
{
    const int w=getWidth(),h=getHeight();int x=200;open.setBounds(x,15,112,32);x+=122;bpm.setBounds(x,15,124,32);x+=126;half.setBounds(x,15,36,32);x+=41;twice.setBounds(x,15,36,32);x+=49;sync.setBounds(x,15,90,32);level.setBounds(w-198,15,88,32);learn.setBounds(w-105,15,95,32);
    const int upper=static_cast<int>(h*0.44);waveArea={176,80,w-190,upper-118};toolbarArea={176,upper-27,w-190,35};
    split.setBounds(25,91,127,25);original.setBounds(25,119,127,23);
    const int stemRowHeight=std::max(25,(upper-200)/4);
    for(size_t i=0;i<4;++i)
    {
        const int y=145+static_cast<int>(i)*stemRowHeight;
        stemFocus[i].setBounds(25,y,70,19);stemSolo[i].setBounds(98,y,24,19);stemMute[i].setBounds(125,y,24,19);
        stemLevel[i].setBounds(25,y+18,124,std::max(8,stemRowHeight-19));
    }
    preset.setBounds(25,upper-54,127,24);controller.setBounds(25,upper-26,127,24);record.setBounds(w-224,63,103,23);exportMidi.setBounds(w-116,63,90,23);
    int tx=toolbarArea.getX();smart.setBounds(tx,toolbarArea.getY(),96,30);tx+=101;grid.setBounds(tx,toolbarArea.getY(),83,30);tx+=87;gridCount.setBounds(tx,toolbarArea.getY(),66,30);tx+=71;manual.setBounds(tx,toolbarArea.getY(),70,30);tx+=75;snap.setBounds(tx,toolbarArea.getY(),84,30);tx+=90;rechop.setBounds(tx,toolbarArea.getY(),78,30);tx+=123;sensitivity.setBounds(tx,toolbarArea.getY(),std::max(38,std::min(120,w-tx-20)),30);
    zoomOut.setBounds(w-92,toolbarArea.getY(),31,30);zoomIn.setBounds(w-56,toolbarArea.getY(),31,30);scroll.setBounds(waveArea.getX()+10,waveArea.getBottom()-22,waveArea.getWidth()-20,20);
    const int bottomY=upper+24,mid=w/2;padArea={16,bottomY,mid-23,h-bottomY-15};inspectorArea={mid+7,bottomY,w-mid-23,h-bottomY-15};
    for(int i=0;i<4;++i)banks[static_cast<size_t>(i)].setBounds(padArea.getX()+13+i*43,padArea.getY()+41,38,27);
    auto gridBounds=padArea.reduced(12);gridBounds.removeFromTop(68);const int cellW=gridBounds.getWidth()/4,cellH=gridBounds.getHeight()/4;
    for(int i=0;i<16;++i)rectangles[static_cast<size_t>(i)]={gridBounds.getX()+(i%4)*cellW+3,gridBounds.getY()+(3-i/4)*cellH+3,cellW-6,cellH-6};
    int ix=inspectorArea.getX()+12,iy=inspectorArea.getY();reverse.setBounds(inspectorArea.getRight()-164,iy+10,73,26);gate.setBounds(inspectorArea.getRight()-85,iy+10,73,26);
    const int sliderW=(inspectorArea.getWidth()-24)/5,sliderH=std::max(67,(inspectorArea.getHeight()-130)/2);
    for(size_t i=0;i<knobs.size();++i){int kx=ix+static_cast<int>(i%5)*sliderW,ky=iy+50+static_cast<int>(i/5)*(sliderH+12);knobs[i].label.setBounds(kx,ky,sliderW,17);knobs[i].slider.setBounds(kx,ky+18,sliderW,sliderH-17);}
    const int row=inspectorArea.getBottom()-44;const int controlWidth=(inspectorArea.getWidth()-42)/4;filter.setBounds(ix,row,controlWidth,30);choke.setBounds(ix+controlWidth+6,row,controlWidth,30);routing.setBounds(ix+(controlWidth+6)*2,row,controlWidth,30);exportAudio.setBounds(ix+(controlWidth+6)*3,row,controlWidth,30);
}
void Editor::paintPanel(juce::Graphics& g,juce::Rectangle<int> r,juce::String label){g.setColour(panel);g.fillRoundedRectangle(r.toFloat(),6);g.setColour(border);g.drawRoundedRectangle(r.toFloat(),6,1);if(label.isNotEmpty())text(g,label,r.removeFromTop(38).reduced(12,0),12,muted);}
void Editor::paint(juce::Graphics& g)
{
    g.fillAll(background);const auto s=processor.snapshot();
    text(g,"CHOP",{17,9,111,32},29,ink);text(g,"STATION",{95,14,105,25},15,accent);text(g,"SAMPLE INSTRUMENT",{18,41,180,15},10,muted);
    g.setColour(border);g.drawHorizontalLine(60,0.0f,static_cast<float>(getWidth()));
    text(g,s->source?s->source->name+"  /  "+(s->focus>0?juce::String(stemNames[s->focus-1]):"Original mix"):processor.statusText(),{176,62,getWidth()-430,19},12,muted);
    text(g,s->focusedAudio()?s->focusedAudio()->key:"--",{getWidth()-320,62,85,18},12,accent,juce::Justification::centredRight);
    paintPanel(g,{16,80,145,toolbarArea.getBottom()-80},"");
    paintWaveform(g,*s);text(g,"SENS",{sensitivity.getX()-38,sensitivity.getY(),35,30},10,muted);paintPanel(g,padArea,"PAD BANK");paintPads(g,*s);paintPanel(g,inspectorArea,"");
    const auto& selectedPad=s->pads[static_cast<size_t>(selected)];
    text(g,"PAD " + juce::String(selected%16+1).paddedLeft('0',2)+"  /  " + juce::String::charToString(static_cast<juce::juce_wchar>('A'+selected/16)),inspectorArea.withHeight(39).reduced(12,0),16,ink);
    text(g,selectedPad.source>0?juce::String(stemNames[selectedPad.source-1]):"Mix",{inspectorArea.getX()+102,inspectorArea.getY()+9,60,27},11,stemColours[static_cast<size_t>(selectedPad.source)]);
    auto meter=juce::Rectangle<int>(inspectorArea.getX()+155,inspectorArea.getY()+19, std::max(20,inspectorArea.getWidth()-340),7);g.setColour(border);g.fillRoundedRectangle(meter.toFloat(),3);g.setColour(accent);g.fillRoundedRectangle(meter.withWidth(static_cast<int>(meter.getWidth()*juce::jlimit(0.f,1.f,processor.level()))).toFloat(),3);
    if(processor.importing()||processor.isSeparating())text(g,processor.isSeparating()?"Separating stems locally...":"Analyzing audio...",waveArea.withHeight(24).reduced(10,0),13,accent);
    else if(processor.statusText().startsWith("Stem separation failed"))text(g,processor.statusText(),waveArea.withHeight(24).reduced(10,0),13,accent);
}
void Editor::paintWaveform(juce::Graphics& g,const State& s)
{
    paintPanel(g,waveArea,"");auto inner=waveArea.reduced(8,12);inner.removeFromBottom(19);
    if(!s.focusedAudio()){text(g,"DROP WAV OR MP3 HERE",inner,22,muted,juce::Justification::centred);return;}
    const double visible=1.0/zoom,offset=scroll.getValue()*(1-visible);const auto& a=*s.focusedAudio();
    const int n=a.audio.getNumSamples();const float mid=static_cast<float>(inner.getCentreY()),height=inner.getHeight()*0.42f;
    g.setColour(border);g.drawHorizontalLine(inner.getCentreY(),static_cast<float>(inner.getX()),static_cast<float>(inner.getRight()));
    g.setColour(stemColours[static_cast<size_t>(s.focus)].withAlpha(0.8f));
    g.saveState();g.reduceClipRegion(inner);
    if(!a.peaks.empty())for(int px=0;px<inner.getWidth();++px){const int bin=juce::jlimit(0,static_cast<int>(a.peaks.size())-1,static_cast<int>((offset+visible*px/inner.getWidth())*a.peaks.size()));const float v=juce::jlimit(0.f,1.f,a.peaks[static_cast<size_t>(bin)])*height;g.drawVerticalLine(inner.getX()+px,mid-v,mid+v);}
    for(int i=0;i<64;++i){const auto& p=s.pads[static_cast<size_t>(i)];if(p.end<=p.start||p.source!=s.focus)continue;const double pos=(static_cast<double>(p.start)/n-offset)/visible;if(pos<0||pos>1)continue;const int x=inner.getX()+static_cast<int>(pos*inner.getWidth());g.setColour(i==selected?ink:stemColours[static_cast<size_t>(s.focus)].withAlpha(0.55f));g.drawVerticalLine(x,static_cast<float>(inner.getY()),static_cast<float>(inner.getBottom()));g.fillRoundedRectangle(static_cast<float>(x+1),static_cast<float>(inner.getY()+2),22,17,2);text(g,juce::String(i+1),{x+1,inner.getY()+2,22,17},11,background,juce::Justification::centred);}
    const int play=processor.playhead();if(play>=0){const auto pos=(static_cast<double>(play)/n-offset)/visible;if(pos>=0&&pos<=1){g.setColour(ink);g.drawVerticalLine(inner.getX()+static_cast<int>(pos*inner.getWidth()),static_cast<float>(inner.getY()),static_cast<float>(inner.getBottom()));}}
    g.restoreState();
}
void Editor::paintPads(juce::Graphics& g,const State& s)
{
    for(int i=0;i<16;++i)
    {
        const int id=s.bank*16+i;
        const auto& p=s.pads[static_cast<size_t>(id)];
        const auto r=rectangles[static_cast<size_t>(i)];
        const bool active=processor.padActive(id);
        const auto colour=stemColours[static_cast<size_t>(p.source)];
        g.setColour(active?colour.withAlpha(0.6f):juce::Colour(0xff26262d));g.fillRoundedRectangle(r.toFloat(),6);
        g.setColour(id==selected?ink:active?colour:border);g.drawRoundedRectangle(r.toFloat(),6,id==selected?2.f:1.f);
        text(g,juce::String(i+1).paddedLeft('0',2),r.withHeight(23).reduced(8,1),13,ink);
        text(g,juce::MidiMessage::getMidiNoteName(p.note,true,true,3),r.withHeight(23).reduced(8,1),11,muted,juce::Justification::centredRight);
        if(p.choke>0)text(g,"G"+juce::String(p.choke),r.withY(r.getBottom()-20).withHeight(18).reduced(8,0),10,colour);
        const auto* source=s.audioFor(p.source);
        if(source&&p.end>p.start&&!source->peaks.empty())
        {
            const auto& peaks=source->peaks;auto area=r.reduced(10,23);g.setColour(colour.withAlpha(0.75f));
            for(int k=0;k<area.getWidth();++k)
            {
                const int sample=p.start+(p.end-p.start)*k/std::max(1,area.getWidth());
                int bin=juce::jlimit(0,static_cast<int>(peaks.size())-1,static_cast<int>(static_cast<double>(sample)/source->audio.getNumSamples()*peaks.size()));
                float v=juce::jlimit(0.f,1.f,peaks[static_cast<size_t>(bin)])*area.getHeight()*0.42f;
                g.drawVerticalLine(area.getX()+k,area.getCentreY()-v,area.getCentreY()+v);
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
                else if(result>=10&&result<=14)safe->processor.update([pad,result](State& state){const int source=result-10;if(state.audioFor(source))state.pads[static_cast<size_t>(pad)].source=source;});
            });
            return;
        }
        pressed = pad; exporting = false; processor.triggerPad(pad, true); return;
    }
    if (!waveArea.contains(e.getPosition())) return;
    if (!s->focusedAudio()) { browse(); return; }
    const auto inner = waveArea.reduced(8, 12);
    const double visible = 1.0 / zoom, offset = scroll.getValue() * (1 - visible);
    for (int i = 1; i < 64; ++i)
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
        menu.addItem(1,"Add slice marker",marker < 0 && s->count < 64);
        menu.addItem(2,"Delete slice marker",marker > 0);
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
        if (!exporting && e.getDistanceFromDragStart() > 6) { exporting = true; auto f = processor.exportMidi(); if (f.existsAsFile()) performExternalDragDropOfFiles({f.getFullPathName()}, false, &exportMidi); }
        return;
    }
    if (marker >= 0)
    {
        const auto s = processor.snapshot(); if (!s->focusedAudio()) return;
        const auto inner = waveArea.reduced(8, 12);
        const double visible = 1.0 / zoom, offset = scroll.getValue() * (1 - visible);
        const int sample = static_cast<int>((offset + visible * (e.x - inner.getX()) / inner.getWidth()) * s->focusedAudio()->audio.getNumSamples());
        processor.moveBoundary(marker, sample);
    }
    else if (pressed >= 0 && !exporting && e.mods.isShiftDown() && e.getDistanceFromDragStart() > 10)
    {
        exporting = true; auto f = processor.exportPad(pressed); if (f.existsAsFile()) performExternalDragDropOfFiles({f.getFullPathName()}, false, this);
    }
}
void Editor::mouseUp(const juce::MouseEvent&){if(pressed>=0)processor.triggerPad(pressed,false);pressed=-1;marker=-1;exporting=false;}
}
