#include "SliceAnalysis.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace chop
{
namespace
{
float mono(const AudioSource& s, int i)
{
    return s.audio.getNumChannels() > 1 ? 0.5f * (s.audio.getSample(0, i) + s.audio.getSample(1, i)) : s.audio.getSample(0, i);
}
}

void analyse(AudioSource& source)
{
    const int length = source.audio.getNumSamples();
    if (length < 2) return;
    constexpr int peakCount = 4096;
    source.peaks.resize(peakCount);
    for (int i = 0; i < peakCount; ++i)
    {
        const int start = static_cast<int>(static_cast<int64_t>(i) * length / peakCount);
        const int end = juce::jlimit(start + 1, length, static_cast<int>(static_cast<int64_t>(i + 1) * length / peakCount));
        float peak = 0.0f;
        for (int j = start; j < end; ++j) peak = std::max(peak, std::abs(mono(source, j)));
        source.peaks[static_cast<size_t>(i)] = peak;
    }

    const int hop = std::max(1, static_cast<int>(source.sampleRate * 0.01));
    std::vector<float> envelope, onset;
    for (int start = 0; start < length; start += hop)
    {
        float energy = 0.0f;
        const int end = std::min(length, start + hop);
        for (int i = start; i < end; ++i) { const float x = mono(source, i); energy += x * x; }
        envelope.push_back(std::sqrt(energy / static_cast<float>(end - start)));
        const auto n = envelope.size();
        onset.push_back(n > 1 ? std::max(0.0f, envelope[n - 1] - envelope[n - 2]) : envelope.back());
    }
    const float maximum = *std::max_element(onset.begin(), onset.end());
    const float threshold = maximum * 0.08f;
    source.transients.clear();
    for (size_t i = 1; i + 1 < onset.size(); ++i)
        if (onset[i] >= threshold && onset[i] > onset[i - 1] && onset[i] >= onset[i + 1]
            && (source.transients.empty() || static_cast<int>(i) * hop - source.transients.back() > hop * 5))
            source.transients.push_back(static_cast<int>(i) * hop);
    source.downbeat = source.transients.empty() ? 0 : source.transients.front();

    float best = 0.0f;
    for (int tempo = 65; tempo <= 190; ++tempo)
    {
        const auto lag = static_cast<size_t>(std::lround(60.0 * source.sampleRate / (tempo * hop)));
        if (lag >= onset.size()) continue;
        float score = 0.0f;
        for (size_t i = lag; i < onset.size(); ++i) score += onset[i] * onset[i - lag];
        score /= static_cast<float>(onset.size() - lag);
        if (score > best) { best = score; source.bpm = tempo; }
    }

    // Chroma estimate from windowed spectral peaks; used as an informational key hint.
    constexpr int order = 12, fftSize = 1 << order;
    juce::dsp::FFT fft(order);
    std::array<float, 12> chroma{};
    std::vector<float> spectrum(2 * fftSize);
    const int stride = std::max(fftSize, length / 48);
    for (int start = 0; start + fftSize < length; start += stride)
    {
        std::fill(spectrum.begin(), spectrum.end(), 0.0f);
        for (int i = 0; i < fftSize; ++i)
            spectrum[static_cast<size_t>(i)] = mono(source, start + i) * (0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * static_cast<float>(i) / fftSize));
        fft.performFrequencyOnlyForwardTransform(spectrum.data());
        for (int bin = 2; bin < fftSize / 2 - 1; ++bin)
        {
            const double hz = bin * source.sampleRate / fftSize;
            if (hz < 65.0 || hz > 3000.0 || spectrum[bin] < spectrum[bin - 1] || spectrum[bin] < spectrum[bin + 1]) continue;
            const int note = static_cast<int>(std::lround(69 + 12 * std::log2(hz / 440.0)));
            chroma[static_cast<size_t>((note % 12 + 12) % 12)] += spectrum[bin];
        }
    }
    constexpr const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    float keyScore = 0.0f;
    for (int root = 0; root < 12; ++root)
        for (int minor = 0; minor <= 1; ++minor)
        {
            const float score = chroma[root] + 0.8f * chroma[(root + (minor ? 3 : 4)) % 12] + 0.9f * chroma[(root + 7) % 12];
            if (score > keyScore) { keyScore = score; source.key = juce::String(names[root]) + (minor ? " min" : " maj"); }
        }
}

int zeroCrossing(const AudioSource& source, int sample, int radius)
{
    const int length = source.audio.getNumSamples();
    if (sample <= 0 || sample >= length) return juce::jlimit(0, length, sample);
    for (int distance = 0; distance <= radius; ++distance)
        for (int sign : { -1, 1 })
        {
            const int i = sample + distance * sign;
            if (i <= 0 || i >= length) continue;
            const float a = mono(source, i - 1), b = mono(source, i);
            if ((a <= 0 && b >= 0) || (a >= 0 && b <= 0)) return i;
        }
    return sample;
}

std::vector<int> chopPoints(const AudioSource& s, ChopMode mode, int count, double bpm, float sensitivity, bool snap)
{
    const int length = s.audio.getNumSamples();
    count = juce::jlimit(1, std::max(1, std::min(64, length)), count);
    std::vector<int> points { 0 };
    const double beat = s.sampleRate * 60.0 / juce::jlimit(30.0, 300.0, bpm);
    for (int i = 1; i < count; ++i)
    {
        const int target = static_cast<int>(static_cast<int64_t>(length) * i / count);
        int chosen = target;
        if (mode == ChopMode::smart)
        {
            const int radius = std::max(1, static_cast<int>(length / count * (0.1f + 0.35f * sensitivity)));
            int best = radius + 1;
            for (int onset : s.transients)
            {
                const int distance = std::abs(onset - target);
                if (distance < best && distance <= radius) { best = distance; chosen = onset; }
            }
            if (best > radius)
            {
                const double subdivision = beat / 4.0;
                const int grid = static_cast<int>(s.downbeat + std::round((target - s.downbeat) / subdivision) * subdivision);
                if (std::abs(grid - target) <= radius) chosen = grid;
            }
        }
        if (snap) chosen = zeroCrossing(s, chosen);
        points.push_back(juce::jlimit(points.back() + 1, length - (count - i), chosen));
    }
    points.push_back(length);
    return points;
}
}
