#include "Mp3Import.h"
#include <limits>

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_FLOAT_OUTPUT
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_STDIO
#if defined(_MSC_VER)
 #pragma warning(push, 0)
#endif
#include "../third_party/minimp3/minimp3_ex.h"
#if defined(_MSC_VER)
 #pragma warning(pop)
#endif

namespace chop
{
namespace
{
struct Mp3Decoder
{
    mp3dec_ex_t decoder{};
    ~Mp3Decoder() { mp3dec_ex_close(&decoder); }
};
}

juce::String decodeMp3(const juce::File& file, AudioSource& source, int maxFrames)
{
    auto stream = file.createInputStream();
    if (!stream) return "Cannot open MP3 file";

    mp3dec_io_t io{};
    io.read = [](void* dest, size_t bytes, void* context) -> size_t {
        auto& input = *static_cast<juce::FileInputStream*>(context);
        return static_cast<size_t>(std::max(0, input.read(dest, static_cast<int>(std::min(bytes, static_cast<size_t>(std::numeric_limits<int>::max()))))));
    };
    io.seek = [](uint64_t position, void* context) -> int {
        auto& input = *static_cast<juce::FileInputStream*>(context);
        if (position > static_cast<uint64_t>(input.getTotalLength())) return -1;
        return input.setPosition(static_cast<juce::int64>(position)) ? 0 : -1;
    };
    io.read_data = stream.get();
    io.seek_data = stream.get();

    Mp3Decoder owner;
    auto& decoder = owner.decoder;
    if (mp3dec_ex_open_cb(&decoder, &io, MP3D_SEEK_TO_SAMPLE) != 0)
        return "MP3 header or frame scan failed";

    const int channels = decoder.info.channels;
    if (channels < 1 || channels > 2 || decoder.info.hz < 8000 || decoder.samples == 0)
        return "Unsupported MP3 audio format";
    const auto frames = decoder.samples / static_cast<uint64_t>(channels);
    if (frames <= 1 || frames > static_cast<uint64_t>(maxFrames))
        return "MP3 exceeds the sampler's audio length limit";

    source.sampleRate = decoder.info.hz;
    source.audio.setSize(channels, static_cast<int>(frames));
    constexpr int blockFrames = 8192;
    std::array<float, blockFrames * 2> interleaved{};
    int written = 0;
    while (written < static_cast<int>(frames))
    {
        const int requested = std::min(blockFrames, static_cast<int>(frames) - written);
        const auto samples = mp3dec_ex_read(&decoder, interleaved.data(), static_cast<size_t>(requested * channels));
        if (decoder.last_error != 0 || samples % static_cast<size_t>(channels) != 0)
            return "MP3 audio decoding failed";
        const int readFrames = static_cast<int>(samples / static_cast<size_t>(channels));
        if (readFrames == 0) break;
        for (int channel = 0; channel < channels; ++channel)
        {
            auto* dest = source.audio.getWritePointer(channel, written);
            for (int frame = 0; frame < readFrames; ++frame)
                dest[frame] = interleaved[static_cast<size_t>(frame * channels + channel)];
        }
        written += readFrames;
    }

    if (written <= 1) return "MP3 contains no decodable audio";
    if (written != static_cast<int>(frames))
        source.audio.setSize(channels, written, true, false, true);
    return {};
}
}
