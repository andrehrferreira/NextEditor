#include "ui/file_icons.h"
#include "ui/icons.h"
#include "ui/theme.h"
#include <algorithm>
#include <cctype>
#include <string>

namespace next {
namespace {

constexpr ImU32 kBlue = IM_COL32(81, 154, 186, 255), kYellow = IM_COL32(203, 203, 65, 255), kOrange = IM_COL32(227, 121, 51, 255), kRed = IM_COL32(204, 62, 68, 255);
constexpr ImU32 kGreen = IM_COL32(141, 193, 73, 255), kPurple = IM_COL32(160, 116, 196, 255), kGrey = IM_COL32(109, 128, 134, 255);

struct Kind {
    std::string_view ends;
    FileIcon icon;
};

/// The first that fits wins, so whole names come before the endings.
constexpr Kind kKinds[] = {
    {".gitignore", {icon::kGitBranch, kOrange}}, {".gitattributes", {icon::kGitBranch, kOrange}}, {".gitmodules", {icon::kGitBranch, kOrange}},
    {"license", {icon::kFileText, kYellow}},     {"cmakelists.txt", {icon::kHammer, kBlue}},      {"dockerfile", {icon::kPackage, kBlue}},
    {"readme.md", {icon::kInfo, kBlue}},         {".md", {icon::kFileText, kBlue}},               {".txt", {icon::kFileText, kGrey}},
    {"-workspace", {icon::kFolderOpen, kBlue}},
    {".json", {icon::kBraces, kYellow}},         {".jsonc", {icon::kBraces, kYellow}},            {".yml", {icon::kSlidersHorizontal, kPurple}},
    {".yaml", {icon::kSlidersHorizontal, kPurple}}, {".toml", {icon::kSlidersHorizontal, kGrey}}, {".ini", {icon::kSlidersHorizontal, kGrey}},
    {".cpp", {icon::kFileCode, kBlue}},          {".cc", {icon::kFileCode, kBlue}},               {".c", {icon::kFileCode, kBlue}},
    {".hpp", {icon::kFileCode, kPurple}},        {".h", {icon::kFileCode, kPurple}},              {".cs", {icon::kFileCode, kBlue}},
    {".py", {icon::kFileCode, kYellow}},         {".ts", {icon::kFileCode, kBlue}},               {".tsx", {icon::kFileCode, kBlue}},
    {".js", {icon::kFileCode, kYellow}},         {".jsx", {icon::kFileCode, kYellow}},            {".mjs", {icon::kFileCode, kYellow}},
    {".rs", {icon::kFileCode, kOrange}},         {".zig", {icon::kZap, kOrange}},                 {".zon", {icon::kZap, kOrange}},
    {".go", {icon::kFileCode, kBlue}},           {".html", {icon::kFileCode, kOrange}},           {".css", {icon::kFileCode, kBlue}},
    {".scss", {icon::kFileCode, kRed}},          {".vue", {icon::kFileCode, kGreen}},             {".sol", {icon::kFileCode, kGrey}},
    {".hlsl", {icon::kSparkles, kPurple}},       {".sql", {icon::kHardDrive, kRed}},              {".sh", {icon::kTerminal, kGreen}},
    {".ps1", {icon::kTerminal, kBlue}},          {".bat", {icon::kTerminal, kBlue}},              {".cmd", {icon::kTerminal, kBlue}},
    {".png", {icon::kImage, kPurple}},           {".jpg", {icon::kImage, kPurple}},               {".jpeg", {icon::kImage, kPurple}},
    {".gif", {icon::kImage, kPurple}},           {".svg", {icon::kImage, kPurple}},               {".ico", {icon::kImage, kPurple}},
    {".webp", {icon::kImage, kPurple}},          {".zip", {icon::kArchive, kRed}},                {".7z", {icon::kArchive, kRed}},
    {".exe", {icon::kFileBox, kGrey}},           {".dll", {icon::kFileBox, kGrey}},               {".lock", {icon::kLockKeyhole, kGrey}},
};

} // namespace

FileIcon IconOf(std::string_view path) {
    std::string name(path.substr(path.find_last_of('/') + 1));
    std::ranges::transform(name, name.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    const auto found = std::ranges::find_if(kKinds, [&](const Kind& kind) { return name.ends_with(kind.ends); });
    return found == std::end(kKinds) ? FileIcon{icon::kFileText, color::kMuted} : found->icon;
}

} // namespace next
