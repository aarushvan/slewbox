#include "dsp.hpp"

#include <fstream>
#include <iostream>
#include <optional>

namespace sb = slewbox;
constexpr std::string_view usage =
    "Usage:\n"
    "  slewbox render --patch saw|granular|fm|sub|file.json\n"
    "    [--note 60 | --seq \"60:0:0.4,64:0.4:0.4\"] [--seconds 2] --out out.wav [--json]\n"
    "  slewbox preset saw|granular|fm|sub\n"
    "  slewbox version\n";

sb::Patch load_patch(std::string_view name) {
    if (std::find(sb::engine_names.begin(), sb::engine_names.end(), name) != sb::engine_names.end())
        return sb::preset(name);
    std::ifstream input(std::string{name}, std::ios::binary);
    if (!input) throw std::runtime_error("cannot open patch: " + std::string(name));
    std::string json;
    char buffer[1024];
    while (input) {
        input.read(buffer, sizeof buffer);
        json.append(buffer, static_cast<std::size_t>(input.gcount()));
        if (json.size() > 65536) throw std::runtime_error("patch exceeds 64 KiB");
    }
    if (!input.eof() || input.bad()) throw std::runtime_error("cannot read patch");
    return sb::parse_patch(json);
}

void render_command(std::span<char*> args) {
    std::optional<std::string_view> patchName, output, note, sequence, seconds;
    bool json = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view flag = args[i];
        if (flag == "--json" && !json) { json = true; continue; }
        auto* field = flag == "--patch" ? &patchName : flag == "--out" ? &output :
                      flag == "--note" ? &note : flag == "--seq" ? &sequence :
                      flag == "--seconds" ? &seconds : nullptr;
        if (!field || *field || i + 1 == args.size())
            throw std::invalid_argument("unknown, repeated or incomplete option: " + std::string(flag));
        *field = args[++i];
    }
    if (!patchName || !output || (note && sequence))
        throw std::invalid_argument("supply --patch and --out, with at most one of --note and --seq");

    const auto patch = load_patch(*patchName);
    double length = seconds ? sb::detail::number(*seconds) : 2;
    if (length < 1.0 / sb::sample_rate || length > sb::max_seconds)
        throw std::invalid_argument("--seconds must be between one sample and 600 seconds");

    std::vector<sb::Note> notes;
    if (sequence) {
        notes = sb::parse_sequence(*sequence);
        if (!seconds) {
            length = 1.0 / sb::sample_rate;
            for (const auto& n : notes)
                length = std::max(length, std::min(sb::max_seconds, n.start + n.duration + patch.releaseSec));
        }
    } else {
        notes.push_back({note ? sb::parse_pitch(*note) : 60, 0, std::min(0.75, length * 0.75)});
    }

    const auto samples = sb::render(patch, notes, sb::frame_at(length));
    std::ofstream wav(std::string{*output}, std::ios::binary);
    if (!wav) throw std::runtime_error("cannot open output: " + std::string(*output));
    sb::write_wav_pcm16(wav, samples);
    wav.close();
    if (!wav) throw std::runtime_error("cannot close WAV output");

    if (json) {
        float peak = 0;
        for (const auto& s : samples) peak = std::max({peak, std::abs(s.left), std::abs(s.right)});
        std::cout << "{\"sampleRate\":" << sb::sample_rate << ",\"channels\":2,\"frames\":"
                  << samples.size() << ",\"peak\":" << peak << "}\n";
    } else {
        std::cout << "Wrote " << samples.size() << " stereo frames to " << *output << '\n';
    }
}

int main(int argc, char** argv) {
    const std::string_view cmd = argc > 1 ? argv[1] : "--help";
    try {
        if (cmd == "version" && argc == 2) std::cout << "slewbox v0.1.0\n";
        else if (cmd == "preset" && argc == 3) std::cout << sb::patch_json(sb::preset(argv[2]));
        else if (cmd == "render") render_command({argv + 2, static_cast<std::size_t>(argc - 2)});
        else if ((cmd == "--help" || cmd == "-h") && argc <= 2) std::cout << usage;
        else { std::cerr << usage; return 2; }
        if (!std::cout) throw std::runtime_error("cannot write standard output");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "slewbox: " << e.what() << '\n';
        return 1;
    }
}
