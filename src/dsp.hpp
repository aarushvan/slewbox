#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <ostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace slewbox {

inline constexpr int sample_rate = 48000;
inline constexpr double tau = 6.2831853071795864769;
inline constexpr double max_seconds = 600;
inline constexpr int table_size = 2048;
inline constexpr std::size_t max_voices = 16;
inline constexpr std::size_t max_grains = 24;

enum class Engine { saw, granular, fm, sub };
inline constexpr std::array<std::string_view, 4> engine_names{
    "saw", "granular", "fm", "sub"
};

struct Patch {
    Engine engine = Engine::saw;
    double cutoffHz = 3600, resonance = 0.28;
    double attackSec = 0.012, decaySec = 0.18, sustain = 0.65, releaseSec = 0.22;
    double detuneCents = 9, fmRatio = 2, fmIndex = 3;
    double grainSizeMs = 75, grainDensity = 32, drive = 1.2, gain = 0.65;
};

struct Parameter {
    std::string_view name;
    double Patch::*value;
    double min, max;
};
inline constexpr Parameter parameters[]{
    {"cutoffHz", &Patch::cutoffHz, 20, 12000}, {"resonance", &Patch::resonance, 0, 0.98},
    {"attackSec", &Patch::attackSec, 0, 5}, {"decaySec", &Patch::decaySec, 0, 5},
    {"sustain", &Patch::sustain, 0, 1}, {"releaseSec", &Patch::releaseSec, 0, 10},
    {"detuneCents", &Patch::detuneCents, 0, 100}, {"fmRatio", &Patch::fmRatio, 0.125, 16},
    {"fmIndex", &Patch::fmIndex, 0, 20}, {"grainSizeMs", &Patch::grainSizeMs, 8, 200},
    {"grainDensity", &Patch::grainDensity, 1, 100}, {"drive", &Patch::drive, 0.1, 12},
    {"gain", &Patch::gain, 0, 1},
};

inline Engine parse_engine(std::string_view name) {
    const auto it = std::find(engine_names.begin(), engine_names.end(), name);
    if (it == engine_names.end()) throw std::invalid_argument("unknown engine: " + std::string(name));
    return static_cast<Engine>(it - engine_names.begin());
}

inline Patch preset(std::string_view name) {
    switch (parse_engine(name)) {
        case Engine::saw: return {};
        case Engine::granular:
            return {Engine::granular, 6200, 0.22, 0.08, 0.30, 0.76, 0.42,
                    31, 2, 3, 95, 45, 1.25, 0.75};
        case Engine::fm:
            return {Engine::fm, 9200, 0.12, 0.003, 0.69, 0.17, 0.45,
                    0, 2.01, 4.6, 75, 32, 1.0, 0.55};
        case Engine::sub:
            return {Engine::sub, 370, 0.25, 0.008, 0.19, 0.77, 0.18,
                    0, 2, 3, 75, 32, 1.35, 0.66};
    }
    return {};
}

namespace detail {
inline bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
inline bool digit(char c) { return c >= '0' && c <= '9'; }

inline std::string_view trim(std::string_view s) {
    while (!s.empty() && space(s.front())) s.remove_prefix(1);
    while (!s.empty() && space(s.back())) s.remove_suffix(1);
    return s;
}

// The grammar is JSON decimal notation, shared by patch values and sequence times.
inline double number(std::string_view s) {
    s = trim(s);
    const auto invalid = [] { throw std::invalid_argument("invalid decimal number"); };
    std::size_t i = 0;
    if (i < s.size() && s[i] == '-') ++i;
    if (i == s.size() || !digit(s[i])) invalid();
    if (s[i] == '0') ++i;
    else while (i < s.size() && digit(s[i])) ++i;
    if (i < s.size() && s[i] == '.') {
        const auto start = ++i;
        while (i < s.size() && digit(s[i])) ++i;
        if (i == start) invalid();
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
        const auto start = i;
        while (i < s.size() && digit(s[i])) ++i;
        if (i == start) invalid();
    }
    if (i != s.size()) invalid();

    double value = 0;
    const auto parsed = std::from_chars(s.data(), s.data() + s.size(), value);
    if (parsed.ec == std::errc::result_out_of_range) {
        // JSON.parse rounds underflow to zero. from_chars reports a range error.
        const std::string token(s);
        char* end = nullptr;
        value = std::strtod(token.c_str(), &end);
        if (end != token.c_str() + token.size() || value != 0) invalid();
    } else if (parsed.ec != std::errc{} || !std::isfinite(value)) {
        invalid();
    }
    return value;
}

class PatchReader {
    std::string_view text_;
    void skip() {
        while (!text_.empty() && space(text_.front())) text_.remove_prefix(1);
    }
    [[noreturn]] static void invalid() { throw std::invalid_argument("invalid patch JSON"); }
    bool take(char c) {
        skip();
        if (text_.empty() || text_.front() != c) return false;
        text_.remove_prefix(1);
        return true;
    }
    char next() {
        if (text_.empty()) invalid();
        const char c = text_.front();
        text_.remove_prefix(1);
        return c;
    }
    std::string string() {
        if (!take('"')) invalid();
        std::string value;
        for (char c = next(); c != '"'; c = next()) {
            if (static_cast<unsigned char>(c) < 32) invalid();
            if (c == '\\') {
                const char escape = next();
                if (escape == 'u') {
                    unsigned code = 0;
                    for (int i = 0; i < 4; ++i) {
                        const char h = next();
                        if (digit(h)) code = code * 16 + h - '0';
                        else if (h >= 'a' && h <= 'f') code = code * 16 + h - 'a' + 10;
                        else if (h >= 'A' && h <= 'F') code = code * 16 + h - 'A' + 10;
                        else invalid();
                    }
                    if (code > 127) invalid(); // Every schema name and engine is ASCII.
                    c = static_cast<char>(code);
                } else {
                    const std::string_view escapes = "\"\\/bfnrt";
                    const auto i = escapes.find(escape);
                    if (i == escapes.npos) invalid();
                    c = "\"\\/\b\f\n\r\t"[i];
                }
            }
            value += c;
        }
        return value;
    }

public:
    explicit PatchReader(std::string_view text) : text_(text) {}
    Patch read() {
        Patch p;
        if (!take('{')) invalid();
        if (!take('}')) {
            do {
                const auto key = string();
                if (!take(':')) invalid();
                if (key == "engine") {
                    p.engine = parse_engine(string());
                } else {
                    const auto it = std::find_if(std::begin(parameters), std::end(parameters),
                        [&](const Parameter& param) { return key == param.name; });
                    if (it == std::end(parameters)) throw std::invalid_argument("unknown patch field: " + key);
                    const auto end = text_.find_first_of(",}");
                    if (end == text_.npos) invalid();
                    p.*(it->value) = number(text_.substr(0, end));
                    text_.remove_prefix(end);
                }
            } while (take(','));
            if (!take('}')) invalid();
        }
        skip();
        if (!text_.empty()) invalid();
        for (const auto& param : parameters) {
            const auto value = p.*(param.value);
            if (value < param.min || value > param.max)
                throw std::invalid_argument("patch field out of range: " + std::string(param.name));
        }
        return p;
    }
};
} // namespace detail

inline Patch parse_patch(std::string_view json) {
    if (json.starts_with("\xEF\xBB\xBF")) json.remove_prefix(3);
    return detail::PatchReader(json).read();
}

inline std::string patch_json(const Patch& p) {
    std::string json = "{\n  \"engine\": \"";
    json += engine_names.at(static_cast<std::size_t>(p.engine));
    json += '"';
    for (const auto& param : parameters) {
        char digits[64];
        const auto out = std::to_chars(digits, digits + sizeof digits, p.*(param.value));
        if (out.ec != std::errc{}) throw std::runtime_error("cannot serialize patch value");
        json += ",\n  \"";
        json += param.name;
        json += "\": ";
        json.append(digits, out.ptr);
    }
    return json + "\n}\n";
}

struct Note { int pitch; double start, duration; };
struct Event { std::uint32_t frame, id; int pitch; bool on; };
struct Stereo { float left, right; };

inline std::uint32_t frame_at(double seconds) {
    return static_cast<std::uint32_t>(std::floor(seconds * sample_rate + 0.5));
}

inline int parse_pitch(std::string_view s) {
    s = detail::trim(s);
    const auto invalid = [] { throw std::invalid_argument("MIDI note must be an integer from 0 through 127"); };
    if (s.empty() || !detail::digit(s.front())) invalid();
    int pitch = 0;
    const auto parsed = std::from_chars(s.data(), s.data() + s.size(), pitch);
    if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || pitch > 127) invalid();
    return pitch;
}

inline std::vector<Note> parse_sequence(std::string_view s) {
    std::vector<Note> notes;
    for (;;) {
        const auto comma = s.find(',');
        const auto note = s.substr(0, comma);
        const auto a = note.find(':');
        const auto b = a == note.npos ? note.npos : note.find(':', a + 1);
        if (b == note.npos || notes.size() == 4096)
            throw std::invalid_argument("expected up to 4096 pitch:start:duration entries");
        const Note n{parse_pitch(note.substr(0, a)), detail::number(note.substr(a + 1, b - a - 1)),
                     detail::number(note.substr(b + 1))};
        if (n.start < 0 || n.duration <= 0 || n.start + n.duration > max_seconds)
            throw std::invalid_argument("sequence notes must fit within 0 through 600 seconds");
        notes.push_back(n);
        if (comma == s.npos) return notes;
        s.remove_prefix(comma + 1);
    }
}

inline std::vector<Event> schedule(std::span<const Note> notes) {
    std::vector<Event> events;
    events.reserve(notes.size() * 2);
    std::uint32_t id = 0;
    for (const auto& n : notes) {
        const auto start = frame_at(n.start);
        const auto end = std::max(start + 1, frame_at(n.start + n.duration));
        events.push_back({start, ++id, n.pitch, true});
        events.push_back({end, id, n.pitch, false});
    }
    std::sort(events.begin(), events.end(), [](const Event& a, const Event& b) {
        if (a.frame != b.frame) return a.frame < b.frame;
        if (a.on != b.on) return !a.on;
        return a.id < b.id;
    });
    return events;
}

inline std::uint32_t sequence_frames(std::span<const Event> events, const Patch& patch) {
    if (events.empty()) return 1;
    return std::min(frame_at(max_seconds), events.back().frame + frame_at(patch.releaseSec));
}

inline double wrap(double phase) { return phase - std::floor(phase); }

inline double poly_blep(double phase, double step) {
    if (phase < step) {
        const double x = phase / step;
        return x + x - x * x - 1;
    }
    if (phase > 1 - step) {
        const double x = (phase - 1) / step;
        return x * x + x + x + 1;
    }
    return 0;
}

inline double saw(double phase, double step) {
    return 2 * phase - 1 - poly_blep(phase, step);
}

struct Envelope {
    enum Stage { off, attack, decay, sustain, release } stage = off;
    std::uint32_t remaining = 0;
    double value = 0;

    void begin(const Patch& p) { value = 0; stage = attack; remaining = frame_at(p.attackSec); }
    void stop(const Patch& p) {
        remaining = frame_at(p.releaseSec);
        stage = remaining ? release : off;
        if (stage == off) value = 0;
    }

    double tick(const Patch& p) {
        for (;;) {
            if (stage == off) return 0;
            if (stage == sustain) return value = p.sustain;
            const double target = stage == attack ? 1 : stage == decay ? p.sustain : 0;
            if (remaining) {
                value += (target - value) / remaining;
                --remaining;
                if (stage == release && !remaining) stage = off;
                return value;
            }
            value = target;
            if (stage == attack) {
                stage = decay;
                remaining = frame_at(p.decaySec);
            } else {
                stage = sustain;
            }
        }
    }
};

struct Filter {
    double low = 0, band = 0, previous = 0;
    double step(double input, double frequency, double damping) {
        low += frequency * band;
        band += frequency * (input - low - damping * band);
        return low;
    }
    double tick(double input, double frequency, double damping) {
        // Interpolate into the 96 kHz filter and average its two output samples.
        const double midway = step((previous + input) * 0.5, frequency, damping);
        previous = input;
        return (midway + step(input, frequency, damping)) * 0.5;
    }
};

class Synth {
    struct Grain { double phase{}, step{}, pan{}; int age{}, length{}; };
    struct Voice {
        Envelope env;
        Filter left, right;
        std::array<Grain, max_grains> grains{};
        std::uint64_t id{}, order{};
        std::uint32_t rng{};
        double velocity{}, step{}, a{}, b{}, sub{}, fm{}, fmDepth{}, untilGrain{};
        double random() {
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            return rng / 4294967296.0;
        }
    };
    std::array<Voice, max_voices> voices_{};
    std::array<double, table_size> table_{}, window_{};
    std::uint64_t order_ = 0;
    Patch patch_;
    double coefficient_{}, damping_{}, detune_{}, grainPeriod_{}, grainGain_{};
    int grainFrames_{};

    static double lookup(const std::array<double, table_size>& table, double phase) {
        const double index = phase * table_size;
        const auto i = static_cast<unsigned>(index);
        const double first = table[i & (table_size - 1)];
        return first + (table[(i + 1) & (table_size - 1)] - first) * (index - i);
    }

    void granular(Voice& v, double& l, double& r) const {
        if (v.untilGrain <= 0) {
            for (auto& g : v.grains) {
                if (g.length) continue;
                g = {v.random(), 0, 0, 0, grainFrames_};
                g.step = v.step * std::pow(detune_, 2 * v.random() - 1);
                g.pan = v.random();
                break;
            }
            v.untilGrain += grainPeriod_;
        }
        --v.untilGrain;
        for (auto& g : v.grains) {
            if (!g.length) continue;
            const double sample = lookup(table_, g.phase) * lookup(window_, double(g.age) / g.length);
            l += sample * (1 - g.pan);
            r += sample * g.pan;
            g.phase = wrap(g.phase + g.step);
            if (++g.age == g.length) g.length = 0;
        }
        l *= grainGain_;
        r *= grainGain_;
    }

public:
    explicit Synth(const Patch& p) {
        for (int i = 0; i < table_size; ++i) {
            const double angle = tau * i / table_size;
            table_[i] = 0.74 * std::sin(angle) + 0.18 * std::sin(angle * 2) + 0.08 * std::sin(angle * 3);
            window_[i] = 0.5 - 0.5 * std::cos(angle);
        }
        set_patch(p);
    }

    void set_patch(const Patch& p) {
        if (p.engine != patch_.engine) {
            for (auto& v : voices_) {
                v.untilGrain = 0;
                for (auto& g : v.grains) g.length = 0;
            }
        }
        patch_ = p;
        coefficient_ = 2 * std::sin(tau * p.cutoffHz / (4 * sample_rate));
        damping_ = 1.6 - 1.5 * p.resonance;
        detune_ = std::pow(2.0, p.detuneCents / 1200);
        grainFrames_ = static_cast<int>(frame_at(p.grainSizeMs / 1000));
        grainPeriod_ = sample_rate / p.grainDensity;
        grainGain_ = 1.5 / std::sqrt(std::max(1.0, grainFrames_ / grainPeriod_));
    }

    void note_on(int pitch, std::uint64_t id, double velocity = 1) {
        Voice* selected = &voices_.front();
        for (auto& v : voices_) {
            if (v.env.stage == Envelope::off) { selected = &v; break; }
            if (v.order < selected->order) selected = &v;
        }
        auto& v = *selected;
        v = {};
        v.id = id;
        v.order = ++order_;
        v.rng = 0x9e3779b9u ^ (static_cast<std::uint32_t>(pitch + 1) * 0x85ebca6bu);
        v.velocity = velocity;
        v.step = 440 * std::pow(2.0, (pitch - 69) / 12.0) / sample_rate;
        v.fmDepth = 1;
        v.env.begin(patch_);
    }

    void note_off(std::uint64_t id) {
        for (auto& v : voices_) {
            if (v.id == id && v.env.stage != Envelope::off && v.env.stage != Envelope::release)
                v.env.stop(patch_);
        }
    }

    Stereo tick() {
        double mixL = 0, mixR = 0;
        for (auto& v : voices_) {
            if (v.env.stage == Envelope::off) continue;
            const double level = v.env.tick(patch_) * v.velocity;
            if (v.env.stage == Envelope::off) continue;
            double l = 0, r = 0;
            switch (patch_.engine) {
                case Engine::saw: {
                    const double stepA = v.step / detune_, stepB = v.step * detune_;
                    const double a = saw(v.a, stepA), b = saw(v.b, stepB);
                    const double sub = 0.22 * std::sin(tau * v.sub);
                    l = 0.57 * a + 0.21 * b + sub;
                    r = 0.21 * a + 0.57 * b + sub;
                    v.a = wrap(v.a + stepA); v.b = wrap(v.b + stepB);
                    v.sub = wrap(v.sub + 0.5 * v.step);
                    break;
                }
                case Engine::granular: granular(v, l, r); break;
                case Engine::fm:
                    l = r = std::sin(tau * v.a + patch_.fmIndex * v.fmDepth * std::sin(tau * v.fm));
                    v.a = wrap(v.a + v.step);
                    v.fm = wrap(v.fm + v.step * patch_.fmRatio);
                    v.fmDepth *= 0.99986;
                    break;
                case Engine::sub:
                    l = r = 0.83 * std::sin(tau * v.sub) + 0.17 * saw(v.a, v.step);
                    v.a = wrap(v.a + v.step);
                    v.sub = wrap(v.sub + 0.5 * v.step);
                    break;
            }
            mixL += std::tanh(v.left.tick(l, coefficient_, damping_) * patch_.drive) * level;
            mixR += std::tanh(v.right.tick(r, coefficient_, damping_) * patch_.drive) * level;
        }
        return {static_cast<float>(0.97 * std::tanh(mixL * patch_.gain)),
                static_cast<float>(0.97 * std::tanh(mixR * patch_.gain))};
    }
};

inline std::vector<Stereo> render_events(const Patch& patch, std::span<const Event> events, std::uint32_t frames) {
    std::vector<Stereo> samples(frames);
    Synth synth(patch);
    std::size_t event = 0;
    for (std::uint32_t i = 0; i < frames; ++i) {
        while (event < events.size() && events[event].frame == i) {
            const auto& e = events[event++];
            if (e.on) synth.note_on(e.pitch, e.id);
            else synth.note_off(e.id);
        }
        samples[i] = synth.tick();
    }
    return samples;
}

inline std::vector<Stereo> render(const Patch& patch, std::span<const Note> notes, std::uint32_t frames) {
    return render_events(patch, schedule(notes), frames);
}

inline void write_wav_pcm16(std::ostream& out, std::span<const Stereo> samples) {
    if (samples.size() > (UINT32_MAX - 36) / 4)
        throw std::length_error("WAV exceeds the RIFF size limit");
    const auto data = static_cast<std::uint32_t>(samples.size() * 4);
    const auto little = [&](std::uint32_t value, unsigned bytes) {
        char encoded[4];
        for (unsigned i = 0; i < bytes; ++i) encoded[i] = static_cast<char>((value >> (8 * i)) & 255);
        out.write(encoded, bytes);
    };
    out.write("RIFF", 4); little(36 + data, 4); out.write("WAVEfmt ", 8);
    little(16, 4); little(1, 2); little(2, 2); little(sample_rate, 4);
    little(sample_rate * 4, 4); little(4, 2); little(16, 2);
    out.write("data", 4); little(data, 4);

    const auto pcm = [](float sample) {
        const double x = std::isfinite(sample) ? std::clamp<double>(sample, -1, 1) : 0;
        return static_cast<std::uint16_t>(std::lround(x * (x < 0 ? 32768 : 32767)));
    };
    std::array<char, 8192> block{};
    std::size_t used = 0;
    for (const auto& frame : samples) {
        for (const auto sample : {frame.left, frame.right}) {
            const auto value = pcm(sample);
            block[used++] = static_cast<char>(value & 255);
            block[used++] = static_cast<char>(value >> 8);
        }
        if (used == block.size()) {
            out.write(block.data(), used);
            used = 0;
        }
    }
    if (used) out.write(block.data(), used);
    if (!out) throw std::runtime_error("WAV write failed");
}

} // namespace slewbox
