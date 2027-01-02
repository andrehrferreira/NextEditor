#include "nextvoice/wave_file.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

namespace next::voice {

namespace {

constexpr float kLoudest = 32767;

template <typename Number>
Number At(const std::string& bytes, size_t place) {
    Number number{};
    if (place + sizeof number <= bytes.size()) std::memcpy(&number, bytes.data() + place, sizeof number);
    return number;
}

} // namespace

std::optional<Sound> ReadWave(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(stream)), {});
    if (!bytes.starts_with("RIFF") || bytes.compare(8, 4, "WAVE")) return std::nullopt;
    bool isOurs = false;
    for (size_t place = 12; place + 8 <= bytes.size();) {
        const size_t size = std::min<size_t>(At<uint32_t>(bytes, place + 4), bytes.size() - place - 8);
        if (!bytes.compare(place, 4, "fmt "))
            isOurs = At<uint16_t>(bytes, place + 10) == 1 && At<uint32_t>(bytes, place + 12) == kRate && At<uint16_t>(bytes, place + 22) == 16;
        if (!bytes.compare(place, 4, "data")) {
            if (!isOurs) return std::nullopt;
            Sound sound(size / 2);
            for (size_t i = 0; i < sound.size(); ++i) sound[i] = static_cast<float>(At<int16_t>(bytes, place + 8 + i * 2)) / kLoudest;
            return sound;
        }
        place += 8 + size + size % 2;
    }
    return std::nullopt;
}

bool WriteWave(const std::filesystem::path& file, const Sound& sound) {
    std::vector<int16_t> samples(sound.size());
    std::ranges::transform(sound, samples.begin(), [](float value) { return static_cast<int16_t>(std::clamp(value, -1.0f, 1.0f) * kLoudest); });
    const auto size = static_cast<uint32_t>(samples.size() * 2);
    const std::array<uint32_t, 11> head{0x46464952, 36 + size, 0x45564157, 0x20746d66, 16, 0x00010001, kRate, kRate * 2, 0x00100002, 0x61746164, size};
    std::filesystem::path part = file;
    part += ".part";
    {
        std::ofstream stream(part, std::ios::binary);
        stream.write(reinterpret_cast<const char*>(head.data()), sizeof head);
        stream.write(reinterpret_cast<const char*>(samples.data()), size);
        if (!stream.flush()) return false;
    }
    std::error_code error;
    std::filesystem::rename(part, file, error);
    return !error;
}

} // namespace next::voice
