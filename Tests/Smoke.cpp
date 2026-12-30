#include "Processor.h"
#include <cmath>
#include <iostream>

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
