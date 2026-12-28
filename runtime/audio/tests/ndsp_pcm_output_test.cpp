#include "double_rock/ndsp_pcm_output.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>

namespace {
int failures = 0;
void Check(bool condition, const char* message)
{
    if (condition) std::cout << "[PASS] " << message << '\n';
    else { std::cout << "[FAIL] " << message << '\n'; ++failures; }
}
}

int main()
{
    using double_rock::audio::NdspPcmOutput;
    using double_rock::audio::PcmFrameQueue;

    PcmFrameQueue queue;
    std::array<std::int16_t, 16> input{};
    for (std::size_t i = 0; i < input.size(); ++i)
        input[i] = static_cast<std::int16_t>(static_cast<int>(i) * 97 - 500);
    Check(queue.Push(input.data(), 8u) == 8u,
          "SPSC queue accepts interleaved stereo frames");
    Check(queue.available_frames() == 8u,
          "SPSC queue reports queued frame count");

    std::array<std::int16_t, 16> output{};
    Check(queue.Pop(output.data(), 8u) == 8u,
          "SPSC queue returns requested frames");
    Check(output == input, "SPSC queue preserves exact left/right sample order");
    Check(queue.available_frames() == 0u,
          "SPSC queue becomes empty after full drain");

    std::array<std::int16_t, 2> one_frame{{1234, -2345}};
    Check(queue.Push(one_frame.data(), 1u) == 1u,
          "SPSC queue accepts data after read/write wrap progression");
    std::array<std::int16_t, 2> popped{};
    Check(queue.Pop(popped.data(), 1u) == 1u && popped == one_frame,
          "SPSC queue round-trips a single stereo frame");

    queue.Reset();
    std::array<std::int16_t, PcmFrameQueue::kCapacityFrames * 2u> full{};
    Check(queue.Push(full.data(), PcmFrameQueue::kCapacityFrames) ==
              PcmFrameQueue::kCapacityFrames,
          "SPSC queue accepts its complete fixed capacity");
    Check(queue.Push(one_frame.data(), 1u) == 0u,
          "SPSC queue drops newest frame rather than overwriting unread audio");
    Check(queue.frames_dropped() == 1u,
          "SPSC queue counts dropped frames");

    queue.Reset();
    Check(queue.available_frames() == 0u && queue.frames_pushed() == 0u,
          "SPSC queue reset clears indices and counters");

    NdspPcmOutput output_backend;
    std::array<std::int16_t, 4> stereo{{100, -100, 200, -200}};
    NdspPcmOutput::PcmSinkThunk(&output_backend, stereo.data(), 2u, 32000u);
    Check(output_backend.queue().available_frames() == 2u,
          "NDSP sink callback enqueues matching 32 kHz PCM");
    NdspPcmOutput::PcmSinkThunk(&output_backend, stereo.data(), 2u, 44100u);
    Check(output_backend.queue().available_frames() == 2u,
          "NDSP sink rejects PCM with a mismatched sample rate");
    Check(output_backend.stats().queue_dropped_frames == 0u,
          "NDSP sink reports no drops for a small input");
    NdspPcmOutput wave_backend;
    std::array<std::int16_t, NdspPcmOutput::kWaveBufferFrames * 2u * 3u> wave_input{};
    wave_backend.PushPcm(wave_input.data(), NdspPcmOutput::kWaveBufferFrames - 1u, 32000u);
    Check(wave_backend.ready_buffers() == 0u,
          "NDSP waits until a complete 256-frame wave is available");
    wave_backend.PushPcm(wave_input.data(), 1u, 32000u);
    Check(wave_backend.ready_buffers() == 1u,
          "NDSP marks one full wave buffer ready without padding");
    wave_backend.PushPcm(wave_input.data(), NdspPcmOutput::kWaveBufferFrames * 2u, 32000u);
    Check(wave_backend.ready_buffers() == 3u,
          "NDSP reports up to three complete hardware wave buffers");

    std::cout << (failures == 0 ? "NDSP PCM output tests passed\n"
                               : "NDSP PCM output tests failed\n");
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
