#include "../src/dsp.hpp"

#include <chrono>
#include <iostream>
#include <limits>
#include <sstream>

namespace sb = slewbox;

void check(bool passed, const char* message) {
    if (!passed) throw std::runtime_error(message);
}

template<class Function>
void rejects(Function f) {
    try { f(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("invalid input was accepted");
}

void patches_and_engines() {
    const std::array notes{sb::Note{60, 0, 0.20}};
    for (const auto name : sb::engine_names) {
        const auto patch = sb::preset(name);
        const auto json = sb::patch_json(patch);
        const auto copy = sb::parse_patch(json);
        check(json == sb::patch_json(copy), "patch JSON did not round-trip");
        const auto frames = sb::frame_at(0.8);
        const auto audio = sb::render(patch, notes, frames);
        const auto again = sb::render(copy, notes, frames);
        double energyL = 0, energyR = 0;
        bool stereo = false;
        for (std::size_t i = 0; i < audio.size(); ++i) {
            const auto [l, r] = audio[i];
            check(std::isfinite(l) && std::isfinite(r), "nonfinite stereo sample");
            check(std::abs(l) < 1 && std::abs(r) < 1, "clipped stereo sample");
            check(l == again[i].left && r == again[i].right, "nondeterministic render");
            energyL += l * l; energyR += r * r;
            stereo |= l != r;
        }
        check(energyL > 0.01 && energyR > 0.01, "silent engine");
        if (name == "saw" || name == "granular") check(stereo, "stereo separation missing");
        check(audio.back().left == 0 && audio.back().right == 0, "render has a residual tail");

        auto extreme = patch;
        extreme.cutoffHz = 12000;
        extreme.resonance = 0.98;
        extreme.detuneCents = 100;
        extreme.grainDensity = 100;
        extreme.grainSizeMs = 200;
        extreme.drive = 12;
        const std::array high{sb::Note{127, 0, 0.3}};
        for (const auto& sample : sb::render(extreme, high, sb::frame_at(0.4))) {
            check(std::isfinite(sample.left) && std::abs(sample.left) < 1 &&
                  std::isfinite(sample.right) && std::abs(sample.right) < 1, "unstable extreme patch");
        }
    }
    const auto partial = sb::parse_patch(R"({"en\u0067ine":"fm","sustain":5e-1})");
    check(partial.engine == sb::Engine::fm && partial.sustain == 0.5, "escaped or partial patch failed");
    check(sb::parse_patch("\xEF\xBB\xBF{\"gain\":1e-400}").gain == 0,
          "UTF-8 BOM or underflow handling disagrees with browser imports");
    for (const char* json : {"[]", "{\"gain\":01}", "{\"gain\":1.}", "{\"gain\":1e}",
                             "{\"gain\":true}", "{\"gain\":2}", "{\"gain\":1e400}", "{\"gain\":0,}",
                             "{\"invalid\":0}", "{}{}", "{\"engine\":\"noise\"}"})
        rejects([&] { sb::parse_patch(json); });
}

void envelope() {
    sb::Patch p;
    p.attackSec = p.decaySec = p.releaseSec = 4.0 / sb::sample_rate;
    p.sustain = 0.5;
    sb::Envelope env;
    env.begin(p);
    for (double expected : {0.25, 0.5, 0.75, 1.0, 0.875, 0.75, 0.625, 0.5, 0.5})
        check(env.tick(p) == expected, "incorrect attack, decay or sustain");
    env.stop(p);
    for (double expected : {0.375, 0.25, 0.125, 0.0})
        check(env.tick(p) == expected, "release failed to reach zero");
    check(env.stage == sb::Envelope::off && env.tick(p) == 0, "voice remained engaged after release");
    p.attackSec = p.decaySec = p.releaseSec = 0;
    p.sustain = 0;
    env.begin(p);
    check(env.tick(p) == 0, "zero-duration decay failed to reach zero sustain");
    env.stop(p);
    check(env.stage == sb::Envelope::off && env.tick(p) == 0, "immediate release failed");
}

void sequence() {
    const auto notes = sb::parse_sequence("60:0:0.05, 64:0:0.05, 67:0.05:0.04,60:0.05:0.09");
    check(notes.size() == 4, "incorrect note count");
    const auto events = sb::schedule(notes);
    check(events.size() == 8 && events[0].on && events[1].on && events[1].frame == 0 &&
          !events[2].on && !events[3].on && events[4].on && events[4].frame == 2400,
          "bad chord scheduling or tie order");
    const auto patch = sb::preset("fm");
    const auto chord = sb::render(patch, notes, 24000);
    const auto single = sb::render(patch, std::span<const sb::Note>{notes}.first(1), 24000);
    std::size_t different = 0;
    for (std::size_t i = 1; i < 2400; ++i)
        different += std::abs(chord[i].left - single[i].left) > 1e-4;
    check(different > 1500, "overlapping notes were not mixed");
    const auto overlap = sb::parse_sequence("60:0:0.05,60:0.025:0.08");
    const auto samePitch = sb::render(patch, overlap, 8000);
    check(std::abs(samePitch[6000].left - single[6000].left) > 1e-4,
          "overlapping notes with the same pitch did not retain independent gates");
    for (const char* input : {"", "128:0:1", "60:0:0", "60:-1:1", "60:600:1", "60:0:1,", "60:0:0.2:4"})
        rejects([&] { sb::parse_sequence(input); });

    const auto tiny = sb::schedule(sb::parse_sequence("60:0.0000125:0.000001"));
    auto shortRelease = patch;
    shortRelease.releaseSec = 0.6 / sb::sample_rate;
    check(tiny[0].frame == 1 && tiny[1].frame == 2 &&
          sb::sequence_frames(tiny, shortRelease) == 3, "short note or release was cut off");
    const auto limit = sb::schedule(sb::parse_sequence("60:599:1"));
    check(sb::sequence_frames(limit, patch) == sb::frame_at(sb::max_seconds),
          "automatic duration exceeded the render limit");
}

void wave_file() {
    std::ostringstream stream(std::ios::binary);
    const std::array samples{sb::Stereo{-2, 2}, sb::Stereo{0, 0}, sb::Stereo{0.5f, -0.5f},
                             sb::Stereo{std::numeric_limits<float>::infinity(),
                                        std::numeric_limits<float>::quiet_NaN()}};
    sb::write_wav_pcm16(stream, samples);
    const auto bytes = stream.str();
    check(bytes.size() == 44 + 4 * samples.size(), "wrong WAV file size");
    const auto little = [&](std::size_t at, unsigned count) {
        std::uint32_t value = 0;
        for (unsigned i = 0; i < count; ++i)
            value |= std::uint32_t(static_cast<unsigned char>(bytes[at + i])) << (8 * i);
        return value;
    };
    check(bytes.substr(0, 4) == "RIFF" && bytes.substr(8, 8) == "WAVEfmt " &&
          bytes.substr(36, 4) == "data", "incorrect chunk identifiers");
    check(little(4, 4) == bytes.size() - 8 && little(16, 4) == 16 &&
          little(20, 2) == 1 && little(22, 2) == 2 && little(24, 4) == 48000 &&
          little(28, 4) == 192000 && little(32, 2) == 4 && little(34, 2) == 16 &&
          little(40, 4) == samples.size() * 4, "incorrect WAV header fields");
    check(little(44, 2) == 0x8000 && little(46, 2) == 0x7fff &&
          little(48, 4) == 0 && little(52, 2) == 0x4000 &&
          little(54, 2) == 0xc000 && little(56, 4) == 0, "incorrect PCM data");
}

void benchmark() {
    using Clock = std::chrono::steady_clock;
    constexpr int frames = 5 * sb::sample_rate;
    for (const auto name : sb::engine_names) {
        sb::Synth synth(sb::preset(name));
        for (std::size_t i = 0; i < sb::max_voices; ++i)
            synth.note_on(48 + static_cast<int>(i), i + 1);
        double checksum = 0;
        const auto begin = Clock::now();
        for (int i = 0; i < frames; ++i) {
            const auto s = synth.tick();
            checksum += s.left + s.right;
        }
        const double time = std::chrono::duration<double>(Clock::now() - begin).count();
        std::cout << name << ": " << frames / time << " frames/s, "
                  << 5 / time << "x real time (" << checksum << ")\n";
    }
}

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--bench") {
            benchmark();
        } else {
            patches_and_engines();
            envelope();
            sequence();
            wave_file();
            std::cout << "All DSP tests passed\n";
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "DSP test failure: " << e.what() << '\n';
        return 1;
    }
}
