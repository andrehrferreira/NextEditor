#include "nexthost/assistant/voice_files.h"
#include "platform/files.h"
#include "platform/web_send.h"

namespace next {
namespace {

/// What nextvoice.exe of this build loads. The sums are of the files that were measured, so a file that changed there is refused.
constexpr const char* kTable = R"json([
 {
  "name": "sherpa-onnx 2.0.4 with ONNX Runtime (MIT)",
  "address": "https://github.com/k2-fsa/sherpa-onnx/releases/download/v2.0.4/sherpa-onnx-v2.0.4-win-x64-shared-MT-Release-no-tts-lib.tar.bz2",
  "size": 8477986,
  "sha256": "cb82aa455d4058ab68b64ba0db79f35aabc407c93b679608116555ea1b6a18ae",
  "licence": "Apache-2.0",
  "licence-address": "https://github.com/k2-fsa/sherpa-onnx/blob/v2.0.4/LICENSE",
  "unpack": {
   "kind": "tar.bz2",
   "folder": "library",
   "inside": "sherpa-onnx-v2.0.4-win-x64-shared-MT-Release-no-tts-lib/lib/",
   "take": [
    {
     "name": "onnxruntime.dll",
     "size": 17799168,
     "sha256": "7f66f939a881baf4f46a2216496798edf4a1429878b646d12674aa62f27d8a25"
    },
    {
     "name": "sherpa-onnx-c-api.dll",
     "size": 5258240,
     "sha256": "7040c4df0b2ef8aceed05e63e5ed97fc23377122b84a6b86798695f879dac57e"
    }
   ]
  }
 },
 {
  "name": "Silero VAD",
  "address": "https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/silero_vad.onnx",
  "size": 643854,
  "sha256": "9e2449e1087496d8d4caba907f23e0bd3f78d91fa552479bb9c23ac09cbb1fd6",
  "licence": "MIT",
  "licence-address": "https://github.com/snakers4/silero-vad/blob/master/LICENSE",
  "unpack": {
   "kind": "none",
   "folder": "silence",
   "inside": "",
   "take": [
    {
     "name": "silero_vad.onnx",
     "size": 643854,
     "sha256": "9e2449e1087496d8d4caba907f23e0bd3f78d91fa552479bb9c23ac09cbb1fd6"
    }
   ]
  }
 },
 {
  "name": "Parakeet TDT 0.6B v3 of NVIDIA, int8",
  "address": "https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/sherpa-onnx-nemo-parakeet-tdt-0.6b-v3-int8.tar.bz2",
  "size": 488140948,
  "sha256": "45894326b0394a80b928be7f80dad937e94275acd0ebbd8de356c95f4d539f9d",
  "licence": "CC-BY-4.0",
  "licence-address": "https://huggingface.co/nvidia/parakeet-tdt-0.6b-v3",
  "unpack": {
   "kind": "tar.bz2",
   "folder": "text",
   "inside": "sherpa-onnx-nemo-parakeet-tdt-0.6b-v3-int8/",
   "take": [
    {
     "name": "encoder.int8.onnx",
     "size": 42455691,
     "sha256": "d3b34b1c10a55f1346d8d7d9ab20e162ecda65dc128c3eb46cc80580d5e126ec"
    },
    {
     "name": "encoder.int8.weights",
     "size": 610897920,
     "sha256": "20ae5418d9d0a91e0ebe711d1c308dc01b63995aa7e46da42ab2b4e53106e98f"
    },
    {
     "name": "decoder.int8.onnx",
     "size": 11845274,
     "sha256": "0222a86147299d4dee90edf95b6d13827edb42ad8b7c9cf0b2582f030937c0b5"
    },
    {
     "name": "joiner.int8.onnx",
     "size": 6355277,
     "sha256": "cbd02f3696e9944970111fb439d9c3fd365a80374565f13f2b9c7007d253fc98"
    },
    {
     "name": "tokens.txt",
     "size": 93939,
     "sha256": "d58544679ea4bc6ac563d1f545eb7d474bd6cfa467f0a6e2c1dc1c7d37e3c35d"
    },
    {
     "name": "ort.config",
     "size": 43,
     "sha256": "50e7833bd35c72db4196a611dfa432ad0446a7c2fa06dbaa93b6d4ae2c864b14"
    }
   ]
  }
 }
])json";

std::vector<VoicePiece> PiecesFrom(const Json& table) {
    std::vector<VoicePiece> pieces;
    for (const Json& each : table) {
        const Json& unpack = each.at("unpack");
        VoicePiece piece{.name = each.at("name"), .address = each.at("address"), .size = each.at("size"), .sha256 = each.at("sha256"), .licence = each.at("licence"), .licenceAddress = each.at("licence-address")};
        piece.isArchive = unpack.at("kind") != "none", piece.inside = unpack.at("inside"), piece.folder = unpack.at("folder");
        for (const Json& file : unpack.at("take")) piece.files.push_back({file.at("name"), file.at("size"), file.at("sha256")});
        pieces.push_back(std::move(piece));
    }
    return pieces;
}

} // namespace

std::vector<VoicePiece> VoicePiecesOf(const VoicePrograms& programs) {
    if (!programs.isCheck) {
        static const std::vector<VoicePiece> own = PiecesFrom(Json::parse(kTable));
        return own;
    }
    const Json given = programs.table.empty() ? Json() : Json::parse(ReadFile(programs.table), nullptr, false);
    if (!given.is_array()) return {};
    std::vector<VoicePiece> pieces = PiecesFrom(given);
    std::erase_if(pieces, [](const VoicePiece& each) { return !IsOwnComputer(each.address); }); // a check never goes to the internet
    return pieces;
}

} // namespace next
