#include "platform/live_texture.h"
#include "platform/host.h"
#include <algorithm>
#include <cstring>
#include <d3d11.h>
#include <vector>

namespace next {
namespace {

constexpr uint32_t kChannels = 4;

/// The picture at half its size. What is transparent gives no color to what is beside it.
std::vector<unsigned char> Half(const unsigned char* pixels, uint32_t width, uint32_t height) {
    const uint32_t halfWidth = std::max(width / 2, 1u), halfHeight = std::max(height / 2, 1u);
    std::vector<unsigned char> half(size_t{halfWidth} * halfHeight * kChannels);
    unsigned char* to = half.data();
    for (uint32_t y = 0; y < halfHeight; ++y) {
        const unsigned char* const above = pixels + size_t{std::min(y * 2, height - 1)} * width * kChannels;
        const unsigned char* const below = pixels + size_t{std::min(y * 2 + 1, height - 1)} * width * kChannels;
        for (uint32_t x = 0; x < halfWidth; ++x, to += kChannels) {
            const size_t left = size_t{std::min(x * 2, width - 1)} * kChannels, right = size_t{std::min(x * 2 + 1, width - 1)} * kChannels;
            const unsigned char* const four[] = {above + left, above + right, below + left, below + right};
            const uint32_t alpha = four[0][3] + four[1][3] + four[2][3] + four[3][3];
            for (size_t c = 0; c < 3; ++c) {
                if (alpha == 4 * 255) to[c] = static_cast<unsigned char>((four[0][c] + four[1][c] + four[2][c] + four[3][c] + 2) / 4);
                else if (alpha) to[c] = static_cast<unsigned char>((four[0][c] * four[0][3] + four[1][c] * four[1][3] + four[2][c] * four[2][3] + four[3][c] * four[3][3]) / alpha);
            }
            to[3] = static_cast<unsigned char>((alpha + 2) / 4);
        }
    }
    return half;
}

} // namespace

LiveTexture::Card LiveTexture::CardOf(const Host& host) {
    auto* device = static_cast<ID3D11Device*>(host.Device());
    if (device) device->AddRef();
    return {{device, [](void* held) { if (held) static_cast<ID3D11Device*>(held)->Release(); }}, Host::Card()};
}

std::unique_ptr<LiveTexture> LiveTexture::Still(const Card& card, const unsigned char* pixels, uint32_t width, uint32_t height) {
    auto* device = static_cast<ID3D11Device*>(card.device.get());
    if (!device) return nullptr;
    std::vector<std::vector<unsigned char>> smaller;
    std::vector<D3D11_SUBRESOURCE_DATA> levels{{pixels, width * kChannels, 0}};
    for (uint32_t w = width, h = height; w > 1 || h > 1;) {
        smaller.push_back(Half(static_cast<const unsigned char*>(levels.back().pSysMem), w, h));
        w = std::max(w / 2, 1u), h = std::max(h / 2, 1u);
        levels.push_back({smaller.back().data(), w * kChannels, 0});
    }
    const D3D11_TEXTURE2D_DESC description{.Width = width, .Height = height, .MipLevels = static_cast<UINT>(levels.size()), .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0},
                                           .Usage = D3D11_USAGE_IMMUTABLE, .BindFlags = D3D11_BIND_SHADER_RESOURCE, .CPUAccessFlags = 0, .MiscFlags = 0};
    auto still = std::make_unique<LiveTexture>();
    if (FAILED(device->CreateTexture2D(&description, levels.data(), &still->m_texture)) || FAILED(device->CreateShaderResourceView(still->m_texture, nullptr, &still->m_view))) return nullptr;
    still->m_width = width, still->m_height = height, still->m_card = card.number;
    return still;
}

LiveTexture::~LiveTexture() { Clear(); }

void* LiveTexture::View() const { return IsLost() ? nullptr : m_view; }

bool LiveTexture::IsLost() const { return m_view && m_card != Host::Card(); }

void LiveTexture::Clear() {
    if (m_view) m_view->Release();
    if (m_texture) m_texture->Release();
    m_view = nullptr, m_texture = nullptr, m_width = m_height = 0;
}

bool LiveTexture::Update(const Host& host, const unsigned char* pixels, uint32_t width, uint32_t height) {
    auto* device = static_cast<ID3D11Device*>(host.Device());
    auto* context = static_cast<ID3D11DeviceContext*>(host.Context());
    if (width != m_width || height != m_height || IsLost()) {
        Clear();
        const D3D11_TEXTURE2D_DESC description{.Width = width, .Height = height, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0},
                                               .Usage = D3D11_USAGE_DYNAMIC, .BindFlags = D3D11_BIND_SHADER_RESOURCE, .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE, .MiscFlags = 0};
        if (FAILED(device->CreateTexture2D(&description, nullptr, &m_texture)) || FAILED(device->CreateShaderResourceView(m_texture, nullptr, &m_view))) return Clear(), false;
        m_width = width, m_height = height, m_card = Host::Card();
    }
    D3D11_MAPPED_SUBRESOURCE target{};
    if (FAILED(context->Map(m_texture, 0, D3D11_MAP_WRITE_DISCARD, 0, &target))) return false;
    const size_t row = size_t{width} * 4;
    for (size_t y = 0; y < height; ++y) std::memcpy(static_cast<unsigned char*>(target.pData) + y * target.RowPitch, pixels + y * row, row);
    context->Unmap(m_texture, 0);
    return true;
}

} // namespace next
