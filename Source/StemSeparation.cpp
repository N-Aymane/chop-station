#include "StemSeparation.h"
#include <algorithm>
#include <cmath>
#include <mutex>
#include <stdexcept>
#if CHOP_HAS_ONNX
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#if JUCE_WINDOWS
#include <windows.h>
#undef min
#undef max
#elif JUCE_MAC
#include <dlfcn.h>
#endif
#endif

namespace chop
{
namespace
{
juce::File moduleDirectory()
{
#if CHOP_HAS_ONNX && JUCE_WINDOWS
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&moduleDirectory), &module))
    {
        wchar_t path[32768]{};
        if (GetModuleFileNameW(module, path, 32768) > 0) return juce::File(juce::String(path)).getParentDirectory();
    }
#elif CHOP_HAS_ONNX && JUCE_MAC
    Dl_info info{};
    if (dladdr(reinterpret_cast<void*>(&moduleDirectory), &info) && info.dli_fname) return juce::File(info.dli_fname).getParentDirectory();
#endif
    return juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
}

#if CHOP_HAS_ONNX
void initialiseRuntime(const juce::File& model)
{
    static std::mutex mutex;
    static juce::DynamicLibrary library;
    static bool initialised = false;
    std::lock_guard<std::mutex> lock(mutex);
    if (initialised) return;
#if JUCE_WINDOWS
    constexpr auto libraryName = "onnxruntime.dll";
#else
    constexpr auto libraryName = "libonnxruntime.dylib";
#endif
    auto runtime = moduleDirectory().getChildFile(libraryName);
    if (!runtime.existsAsFile()) runtime = model.getSiblingFile(libraryName);
    if (!library.open(runtime.getFullPathName())) throw std::runtime_error("Local ONNX Runtime library is missing");
    using GetApi = const OrtApiBase* (ORT_API_CALL*)();
    const auto getApi = reinterpret_cast<GetApi>(library.getFunction("OrtGetApiBase"));
    if (!getApi) throw std::runtime_error("ONNX Runtime API unavailable");
    const auto* api = getApi()->GetApi(ORT_API_VERSION);
    if (!api) throw std::runtime_error("ONNX Runtime version mismatch");
    Ort::InitApi(api);
    initialised = true;
}

juce::AudioBuffer<float> resample(const juce::AudioBuffer<float>& source, double sourceRate, double destinationRate, int length)
{
    juce::AudioBuffer<float> output(2, length);
    if (std::abs(sourceRate-destinationRate) < 0.01 && source.getNumSamples() == length)
    {
        for (int c=0;c<2;++c) output.copyFrom(c,0,source,std::min(c,source.getNumChannels()-1),0,length);
        return output;
    }
    const double ratio = sourceRate / destinationRate;
    const int delay = static_cast<int>(std::ceil(juce::WindowedSincInterpolator::getBaseLatency() / ratio));
    std::vector<float> temporary(static_cast<size_t>(length + delay));
    for (int channel=0;channel<2;++channel)
    {
        juce::WindowedSincInterpolator interpolator;
        interpolator.process(ratio,source.getReadPointer(std::min(channel,source.getNumChannels()-1)),temporary.data(),length+delay,source.getNumSamples(),0);
        output.copyFrom(channel,0,temporary.data()+delay,length);
    }
    return output;
}
#endif
}

juce::File defaultStemModel()
{
    const auto bundled=moduleDirectory().getChildFile("htdemucs.onnx");
    if(bundled.existsAsFile())return bundled;
    const auto configured=juce::SystemStats::getEnvironmentVariable("CHOP_STEM_MODEL",{});
    if(configured.isNotEmpty()&&juce::File::isAbsolutePath(configured))return juce::File(configured);
    return bundled;
}
bool stemEngineAvailable()
{
#if CHOP_HAS_ONNX
    return defaultStemModel().existsAsFile();
#else
    return false;
#endif
}

StemSources separateAudio(const AudioSource& source, const juce::File& model, const std::function<bool(float)>& progress)
{
#if CHOP_HAS_ONNX
    if (!model.existsAsFile()) throw std::runtime_error("Local HTDemucs model is missing");
    constexpr int segment = 343980, overlap = segment / 4, stride = segment - overlap;
    constexpr double rate = 44100.0;
    const int originalLength = source.audio.getNumSamples();
    const auto total = static_cast<int>(std::ceil(originalLength * rate / source.sampleRate));
    if (total < 2 || total > 13230000 || originalLength > 28800000) throw std::runtime_error("Separate clips of up to five minutes at a time");
    if (!progress(0.01f)) return {};
    initialiseRuntime(model);
    Ort::Env environment(ORT_LOGGING_LEVEL_WARNING, "ChopStation");
    Ort::SessionOptions options;
    options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    options.SetIntraOpNumThreads(std::max(1,std::min(4,juce::SystemStats::getNumCpus()/2)));
    options.SetInterOpNumThreads(1);
#if JUCE_WINDOWS
    Ort::Session session(environment, model.getFullPathName().toWideCharPointer(), options);
#else
    Ort::Session session(environment, model.getFullPathName().toRawUTF8(), options);
#endif
    if (!progress(0.06f)) return {};
    auto inputAudio = resample(source.audio, source.sampleRate, rate, total);
    std::array<juce::AudioBuffer<float>,4> accumulators;
    for (auto& buffer : accumulators) { buffer.setSize(2,total); buffer.clear(); }
    std::vector<float> weights(static_cast<size_t>(total),0.0f), input(static_cast<size_t>(2*segment),0.0f);
    const std::array<int64_t,3> shape{1,2,segment};
    auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,OrtMemTypeDefault);
    const char* inputNames[] = {"mix"}; const char* outputNames[] = {"stems"};
    const int chunks = std::max(1,1+std::max(0,total-segment+stride-1)/stride);
    for (int chunk=0;chunk<chunks;++chunk)
    {
        if (!progress(0.06f+0.86f*static_cast<float>(chunk)/chunks)) return {};
        const int start=chunk*stride, count=std::min(segment,total-start);
        std::fill(input.begin(),input.end(),0.0f);
        for (int channel=0;channel<2;++channel) std::copy_n(inputAudio.getReadPointer(channel,start),count,input.data()+channel*segment);
        auto tensor=Ort::Value::CreateTensor<float>(memory,input.data(),input.size(),shape.data(),shape.size());
        auto result=session.Run(Ort::RunOptions{nullptr},inputNames,&tensor,1,outputNames,1);
        if (result.empty() || !result[0].IsTensor()) throw std::runtime_error("Unexpected stem model output");
        const auto resultShape=result[0].GetTensorTypeAndShapeInfo().GetShape();
        if (resultShape!=std::vector<int64_t>{1,4,2,segment}) throw std::runtime_error("The selected model is not a supported four-stem HTDemucs export");
        const float* data=result[0].GetTensorData<float>();
        for (int i=0;i<count;++i)
        {
            float weight=1.0f;
            if (chunk>0 && i<overlap) weight=static_cast<float>(i+1)/overlap;
            if (chunk+1<chunks && i>=segment-overlap) weight=static_cast<float>(segment-i)/overlap;
            weights[static_cast<size_t>(start+i)]+=weight;
            for (int stem=0;stem<4;++stem)
                for (int channel=0;channel<2;++channel)
                    accumulators[static_cast<size_t>(stem)].addSample(channel,start+i,data[(stem*2+channel)*segment+i]*weight);
        }
    }
    if (!progress(0.93f)) return {};
    StemSources outputs;
    constexpr const char* names[]={"Drums","Bass","Vocals","Other"};
    constexpr int order[]={0,1,3,2};
    for (int stem=0;stem<4;++stem)
    {
        auto& buffer=accumulators[static_cast<size_t>(order[stem])];
        for (int c=0;c<2;++c) for(int i=0;i<total;++i) buffer.setSample(c,i,buffer.getSample(c,i)/std::max(weights[static_cast<size_t>(i)],0.000001f));
        auto audio=std::make_shared<AudioSource>();
        audio->name=names[stem]; audio->sampleRate=source.sampleRate;
        audio->audio=resample(buffer,rate,source.sampleRate,originalLength);
        analyse(*audio); audio->bpm=source.bpm; audio->downbeat=source.downbeat;
        outputs[static_cast<size_t>(stem)]=audio;
        if(!progress(0.94f+0.015f*(stem+1)))return {};
    }
    return outputs;
#else
    juce::ignoreUnused(source,model,progress);
    throw std::runtime_error("Build with ONNX Runtime and a local HTDemucs model to enable separation");
#endif
}
}
