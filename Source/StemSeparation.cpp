#include "StemSeparation.h"
#include <algorithm>
#include <cmath>
#include <cstring>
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
// Keep the same numeric safety margin as the sampler's import/state validation.
// Ordinary samples above nominal full scale are preserved; extreme magnitudes
// can overflow the energy calculations even when the input itself is finite.
constexpr float maximumSampleMagnitude = 1.0e12f;

void requireValidSamples(const float* samples, size_t count, const char* error)
{
    if (!std::all_of(samples, samples + count, [](float sample) {
        return std::isfinite(sample) && std::abs(sample) <= maximumSampleMagnitude;
    }))
        throw std::runtime_error(error);
}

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

// Sequential resampling keeps the interpolator history between model chunks.
class ModelInput
{
public:
    explicit ModelInput(const AudioSource& audio) : source(audio.audio), ratio(audio.sampleRate / 44100.0)
    {
        if (ratio == 1.0) return;
        const int delay = static_cast<int>(std::ceil(juce::WindowedSincInterpolator::getBaseLatency() / ratio));
        std::vector<float> discarded(static_cast<size_t>(delay));
        for (int channel = 0; channel < 2; ++channel) readResampled(channel, discarded.data(), delay);
    }
    void read(int channel, float* destination, int count)
    {
        if (count <= 0) return;
        if (ratio == 1.0)
        {
            const int available = std::min(count, source.getNumSamples() - consumed[static_cast<size_t>(channel)]);
            std::copy_n(source.getReadPointer(std::min(channel,source.getNumChannels()-1),consumed[static_cast<size_t>(channel)]),available,destination);
            std::fill(destination+available,destination+count,0.0f);
            consumed[static_cast<size_t>(channel)] += available;
        }
        else readResampled(channel, destination, count);
    }
private:
    void readResampled(int channel, float* destination, int count)
    {
        auto& position = consumed[static_cast<size_t>(channel)];
        const int available = source.getNumSamples() - position;
        const float zero = 0.0f;
        const auto* input = available>0 ? source.getReadPointer(std::min(channel, source.getNumChannels()-1)) + position : &zero;
        const int used = interpolators[static_cast<size_t>(channel)].process(ratio,input,destination,count,std::max(1,available),0);
        position += std::min(available,used);
    }
    const juce::AudioBuffer<float>& source;
    double ratio;
    std::array<int,2> consumed{};
    std::array<juce::WindowedSincInterpolator,2> interpolators;
};

// Feed finalized, overlap-added blocks to each destination stem without retaining
// a second full-length copy at the model sample rate.
class StemWriter
{
public:
    void initialise(float* destination, int frames, double rate)
    {
        output = destination; length = frames; ratio = 44100.0 / rate;
        delay = ratio == 1.0 ? 0 : static_cast<int>(std::ceil(juce::WindowedSincInterpolator::getBaseLatency() / ratio));
    }
    void append(const float* samples, int count, bool final)
    {
        if (ratio == 1.0)
        {
            const int toWrite = std::min(count, length - written);
            std::copy_n(samples,toWrite,output+written);
            written += toWrite;
            return;
        }
        pending.insert(pending.end(), samples, samples + count);
        const int available = static_cast<int>(pending.size());
        // Leave a few input samples for the next block so only the final block
        // can feed zeroes beyond the end of the source.
        const int safeCount = std::max(0, static_cast<int>(std::floor((available - 2.0) / ratio)));
        const int needed = length - written + delay;
        const int toProduce = final ? needed : std::min(needed, safeCount);
        if (toProduce <= 0) return;
        converted.resize(static_cast<size_t>(toProduce));
        const float zero = 0.0f;
        const int used = interpolator.process(ratio,available>0?pending.data():&zero,converted.data(),toProduce,std::max(1,available),0);
        const int discard = std::min(delay,toProduce);
        delay -= discard;
        const int toWrite = std::min(length-written,toProduce-discard);
        std::copy_n(converted.data()+discard,toWrite,output+written);
        written += toWrite;
        pending.erase(pending.begin(), pending.begin()+std::min(available,used));
    }
    bool complete() const { return written == length; }
private:
    float* output = nullptr;
    double ratio = 1.0;
    int length = 0, written = 0, delay = 0;
    juce::WindowedSincInterpolator interpolator;
    std::vector<float> pending, converted;
};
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
    if (originalLength < 2 || originalLength > 48000000 || source.audio.getNumChannels() < 1
        || !std::isfinite(source.sampleRate) || source.sampleRate < 8000.0 || source.sampleRate > 384000.0)
        throw std::runtime_error("Audio exceeds the sampler's supported length or sample rate");
    if (!std::isfinite(source.bpm)) throw std::runtime_error("Audio has an invalid tempo");
    const auto total = static_cast<int>(std::ceil(originalLength * rate / source.sampleRate));
    if (total < 2) throw std::runtime_error("Audio is too short to separate");
    if (!progress(0.01f)) return {};
    // Validate before starting the model or allocating the full-length stems.
    for (int channel = 0; channel < std::min(2, source.audio.getNumChannels()); ++channel)
    {
        requireValidSamples(source.audio.getReadPointer(channel), static_cast<size_t>(originalLength),
                            "Source audio contains non-finite or out-of-range samples");
        if (!progress(0.01f)) return {};
    }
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
    ModelInput inputReader(source);
    std::vector<float> input(static_cast<size_t>(2*segment),0.0f);
    constexpr const char* names[]={"Drums","Bass","Other","Vocals"};
    std::array<std::shared_ptr<AudioSource>,4> audio;
    std::array<StemWriter,8> writers;
    std::array<std::vector<float>,8> tails;
    std::vector<float> block(static_cast<size_t>(segment));
    for (int stem = 0; stem < 4; ++stem)
    {
        auto& output = audio[static_cast<size_t>(stem)];
        output = std::make_shared<AudioSource>();
        output->name = names[stem]; output->sampleRate = source.sampleRate;
        output->audio.setSize(2,originalLength);
        for (int channel=0;channel<2;++channel)
        {
            const auto index = static_cast<size_t>(stem*2+channel);
            writers[index].initialise(output->audio.getWritePointer(channel),originalLength,source.sampleRate);
            tails[index].resize(static_cast<size_t>(overlap));
        }
    }
    const std::array<int64_t,3> shape{1,2,segment};
    auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,OrtMemTypeDefault);
    const char* inputNames[] = {"mix"}; const char* outputNames[] = {"stems"};
    const int chunks = std::max(1,1+std::max(0,total-segment+stride-1)/stride);
    for (int chunk=0;chunk<chunks;++chunk)
    {
        if (!progress(0.06f+0.86f*static_cast<float>(chunk)/chunks)) return {};
        const int start=chunk*stride, count=std::min(segment,total-start);
        const int retained = chunk > 0 ? overlap : 0;
        for (int channel=0;channel<2;++channel)
        {
            auto* samples = input.data()+channel*segment;
            if (retained) std::memmove(samples,samples+stride,static_cast<size_t>(overlap)*sizeof(float));
            inputReader.read(channel,samples+retained,count-retained);
            std::fill(samples+count,samples+segment,0.0f);
        }
        requireValidSamples(input.data(), input.size(), "Stem input resampling produced non-finite or out-of-range samples");
        const bool silent = std::all_of(input.begin(),input.end(),[](float sample){return sample==0.0f;});
        std::vector<Ort::Value> result;
        const float* data = nullptr;
        if (!silent)
        {
            auto tensor=Ort::Value::CreateTensor<float>(memory,input.data(),input.size(),shape.data(),shape.size());
            result=session.Run(Ort::RunOptions{nullptr},inputNames,&tensor,1,outputNames,1);
            if (result.empty() || !result[0].IsTensor()) throw std::runtime_error("Unexpected stem model output");
            const auto resultInfo = result[0].GetTensorTypeAndShapeInfo();
            if (resultInfo.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT
                || resultInfo.GetShape() != std::vector<int64_t>{1,4,2,segment})
                throw std::runtime_error("The selected model is not a supported four-stem float32 HTDemucs export");
            data=result[0].GetTensorData<float>();
            requireValidSamples(data, resultInfo.GetElementCount(), "Stem model produced non-finite or out-of-range samples");
        }
        const bool final = chunk+1==chunks;
        const int finalized = final ? count : stride;
        for (size_t channel=0;channel<writers.size();++channel)
        {
            const auto* samples = data ? data+channel*segment : nullptr;
            if (samples) std::copy_n(samples,finalized,block.data());
            else std::fill_n(block.data(),finalized,0.0f);
            if (retained)
                for (int i=0;i<overlap;++i)
                    block[static_cast<size_t>(i)] = (tails[channel][static_cast<size_t>(i)] * static_cast<float>(overlap-i) + block[static_cast<size_t>(i)] * static_cast<float>(i+1)) / static_cast<float>(overlap+1);
            writers[channel].append(block.data(),finalized,final);
            if (!final)
            {
                if (samples) std::copy_n(samples+stride,overlap,tails[channel].data());
                else std::fill(tails[channel].begin(),tails[channel].end(),0.0f);
            }
        }
    }
    if (!progress(0.93f)) return {};
    StemSources outputs;
    constexpr int order[]={0,1,3,2};
    for (int stem=0;stem<4;++stem)
    {
        const int index=order[stem];
        if (!writers[static_cast<size_t>(index*2)].complete() || !writers[static_cast<size_t>(index*2+1)].complete())
            throw std::runtime_error("Stem resampling did not produce the full source length");
        auto& result = audio[static_cast<size_t>(index)];
        for (int channel = 0; channel < result->audio.getNumChannels(); ++channel)
            requireValidSamples(result->audio.getReadPointer(channel), static_cast<size_t>(originalLength),
                                "Stem output resampling produced non-finite or out-of-range samples");
        analyse(*result); result->bpm=source.bpm; result->downbeat=source.downbeat;
        outputs[static_cast<size_t>(stem)]=result;
        if(!progress(0.94f+0.015f*(stem+1)))return {};
    }
    return outputs;
#else
    juce::ignoreUnused(source,model,progress);
    throw std::runtime_error("Build with ONNX Runtime and a local HTDemucs model to enable separation");
#endif
}
}
