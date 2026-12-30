#include "Processor.h"
#include <cmath>
#include <iostream>
#include <numeric>

namespace
{
bool check(bool result, const char* description)
{
    std::cout << (result ? "PASS " : "FAIL ") << description << '\n';
    return result;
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
            for(int i=0;i<fixtureLength;++i)
            {
                const float reference=separated->source->audio.getSample(0,i);
                float reconstructed=0;
                for(const auto& stem:separated->stems){const float value=stem->audio.getSample(0,i);finite=finite&&std::isfinite(value);reconstructed+=value;}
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
        if(kit->stems[0])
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
            if(stem){firstPeak=std::max(firstPeak,stem->audio.getMagnitude(rate,rate));lastPeak=std::max(lastPeak,stem->audio.getMagnitude(length-rate*2,rate));}
        }
        ok &= check(aligned,"Over-five-minute 22.05 kHz audio produces four full-length, aligned stereo stems");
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
