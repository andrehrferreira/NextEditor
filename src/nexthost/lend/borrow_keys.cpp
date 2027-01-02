#include "nexthost/lend/borrower.h"
#include "nexthost/lend/checks.h"
#include "nexthost/services/file_kinds.h"
#include "nexthost/services/lent_work.h"
#include "platform/files.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <ranges>
#include <utility>

/// What TeamBorrower does for the services with a key that others lend, and how each request goes on the disk.
namespace next::lend {
namespace {

namespace fs = std::filesystem;

/// Of one file that a service made, and of an answer to a question.
constexpr uint64_t kLargestMade = 200 << 20, kLargestAnswer = 1 << 20;
constexpr size_t kLongestEnd = 6;

/// It becomes a part of a path here.
bool IsPlainEnd(std::string_view end) {
    return end.size() > 1 && end.size() <= kLongestEnd && end.front() == '.' && std::ranges::all_of(end.substr(1), [](char letter) { return (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9'); });
}

} // namespace

std::string TeamBorrower::Keep(Request request, const std::vector<Picture>& pictures) {
    std::error_code problem;
    fs::create_directories(FolderOf(request), problem);
    for (size_t i = 0; i < pictures.size(); ++i) {
        request.pictures.push_back({{"size", pictures[i].bytes.size()}, {"type", pictures[i].type}});
        if (const std::string wrong = WriteWhole(PictureOf(request, i), pictures[i].bytes); !wrong.empty()) return m_toSweep = true, "The pictures could not be written: " + wrong;
    }
    m_open.push_back(std::move(request));
    if (!Write()) return m_open.pop_back(), m_toSweep = true, "The request could not be written on the disk";
    Dies("borrow-asked");
    return {};
}

Json TeamBorrower::WordFor(const Request& request) const {
    Json word = {{"say", "lend-make"}, {"id", request.id}, {"kind", request.kind}};
    if (IsOfService(request.kind)) {
        const Json& work = request.pictures.back();
        word["most"] = request.most, word["work"] = {{"file", work.at("file")}, {"size", work.at("size")}};
        word["pictures"] = Json(request.pictures.begin(), request.pictures.end() - 1);
    } else if (request.pictures.empty()) word["words"] = request.words;
    else word["pictures"] = request.pictures;
    return word;
}

std::string TeamBorrower::WhyNotOfKey(const Request& request, const Json& file) {
    const services::Kind kind = ServiceKindOf(request.kind).words->kind;
    const std::string& end = file["end"].get_ref<const std::string&>();
    const uint64_t size = file["size"];
    if (services::IsAnswer(kind)) return end == ".json" && size <= kLargestAnswer ? "" : "something that is no answer";
    if (!IsPlainEnd(end) || !services::Makes(kind, services::FormatOfName("x" + end))) return std::format("a file that is not {}", services::ThingOf(kind));
    return size > kLargestMade ? std::format("a file of more than {} MB", kLargestMade >> 20) : "";
}

// ─── For the part with the services ─────────────────────────────────────────

Json TeamBorrower::Services() const {
    Json all = Json::array();
    if (!IsInNetwork()) return all;
    for (Json& each : m_services.All()) {
        const std::string pc = each["id"];
        const team::Members::Person* person = m_members.PersonOf(pc);
        if (!person) continue; // it is taken out, and says nothing any more
        each["pc"] = NameOf(pc), each["person"] = person->id, each["name"] = person->name, each["isOn"] = IsOn(pc);
        all.push_back(std::move(each));
    }
    return all;
}

std::string TeamBorrower::WhyNotAskKey(const std::string& pc, const std::string& kind, double most, size_t pictures, size_t largestPicture) const {
    if (!IsInNetwork()) return "The network of the team is off";
    const Json all = Services();
    const auto thing = std::ranges::find_if(all, [&](const Json& each) { return each["id"] == pc && each["kind"] == kind; });
    const std::string name = NameOf(pc);
    if (thing == all.end()) return IsOn(pc) ? std::format("{} does not lend this to you now", name) : std::format("{} is off", name);
    const std::string service = (*thing)["serviceName"];
    if (!(*thing)["isOn"].get<bool>()) return std::format("{}, which lends {} to you, is off", name, service);
    if (!(*thing)["isReady"].get<bool>()) return (*thing)["why"].get_ref<const std::string&>().empty() ? std::format("{} is not ready at {}", service, name) : Said(name, (*thing)["why"]);
    if (const size_t takes = (*thing)["takes"]; pictures > takes) return std::format("{} does not take {} pictures to start from", service, pictures);
    if (largestPicture > kLargestPicture) return std::format("The team takes pictures of at most {} MB", kLargestPicture >> 20);
    const auto isThere = [&](const Request& each) { return each.pc == pc && IsOfService(each.kind) && !each.HasEnded(); };
    if (std::ranges::count_if(m_open, isThere) >= static_cast<std::ptrdiff_t>(kMostOpen)) return std::format("{} of your requests are at the services of {} already", kMostOpen, name);
    // What it did not hear of yet is not in what it said.
    double more = 0;
    for (const Request& each : m_open)
        if (isThere(each) && each.kind == kind && !each.isHeard) more += static_cast<double>(each.most);
    for (const auto& [use, when] : {std::pair("week", "until Monday"), std::pair("day", "today")}) {
        const double used = (*thing)[use][0].get<double>() + more, limit = (*thing)[use][1];
        if (used + std::ceil(most) > limit) return std::format("This can take {:.0f}, and {:.0f} of {:.0f} {} of {} of {} are left {}", std::ceil(most), std::max(0.0, std::floor(limit - used)), limit, (*thing)["unit"].get<std::string>(), service, (*thing)["name"].get<std::string>(), when);
    }
    return {};
}

std::string TeamBorrower::AskKey(const std::string& name, const std::string& pc, const std::string& kind, double most, const std::vector<Picture>& pictures, const std::string& work) {
    if (std::ranges::contains(m_open, name, &Request::name)) return {};
    size_t largest = 0;
    for (const Picture& picture : pictures) {
        if (!IsPictureType(picture.type) || picture.bytes.empty()) return "The team takes pictures in PNG, JPEG and WebP";
        largest = std::max(largest, picture.bytes.size());
    }
    if (work.empty() || work.size() > services::kMostWorkFile) return std::format("The team takes at most {} MB of words", services::kMostWorkFile >> 20);
    if (std::string why = WhyNotAskKey(pc, kind, most, pictures.size(), largest); !why.empty()) return why;
    Request request = {.name = name, .id = {}, .pc = pc, .pcName = NameOf(pc), .words = {}, .asked = TimeNow(), .kind = kind, .most = static_cast<uint64_t>(std::ceil(most))};
    if (!team::AddRandomHex(kIdSize / 2, request.id)) return "Windows gave no number for the request";
    std::vector<Picture> files = pictures;
    files.push_back({.type = kWork, .bytes = work});
    return Keep(std::move(request), files);
}

} // namespace next::lend
