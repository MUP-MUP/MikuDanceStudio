#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/d3d_wrapper.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "device_lifecycle.hpp"
#include "texture_sample.hpp"

#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <wrl/client.h>

namespace mikudancestudio {
namespace {

constexpr UINT kDefault = UINT(-1);

template <class Entry, size_t N>
Entry* FindTextureSlot(Entry (&entries)[N], const wchar_t* path) {
    if (!path || !*path)
        return nullptr;
    for (auto& entry : entries)
        if (!entry.path || wcscmp(entry.path, path) == 0)
            return &entry;
    return nullptr;
}

// Hash index over the pool, which itself stays a contiguous array whose
// layout is pinned to the original binary (no room for a map member).
// FindTextureEntry runs per material per frame, so the linear wcscmp scan
// over every loaded texture was the hot path; this makes hits O(1).
// Keyed by a 64-bit FNV-1a hash of the path rather than the path itself:
// a std::wstring key would allocate on every lookup in C++17 (no
// heterogeneous unordered_map lookup), and correctness never depends on
// the hash -- a hit is verified with wcscmp, and any miss or stale slot
// falls back to the exact linear scan above, which then repairs the index.
// That keeps invalidation simple: ClearTextureCache drops the index, a
// different renderer resets it, and slots cleared or reused by any other
// route fail verification and self-heal instead of returning a wrong entry.
// ReloadTextureCache keeps paths in place, so the index stays valid there.
struct TextureIndex {
    const D3DRenderer* owner = nullptr;
    std::unordered_map<std::uint64_t, std::size_t> slotByHash;
};

TextureIndex& Index() {
    static TextureIndex index;
    return index;
}

std::uint64_t PathHash(const wchar_t* path) {
    std::uint64_t hash = 14695981039346656037ull;
    for (; *path; ++path) {
        hash ^= static_cast<std::uint16_t>(*path);
        hash *= 1099511628211ull;
    }
    return hash;
}

template <class Renderer> auto* FindIndexed(Renderer* renderer, const wchar_t* path) {
    using Entry = std::remove_reference_t<decltype(renderer->resourcePool[0])>;
    Entry* found = nullptr;
    if (path && *path) {
        auto& index = Index();
        if (index.owner != renderer) {
            index.slotByHash.clear();
            index.owner = renderer;
        }
        const auto it = index.slotByHash.find(PathHash(path));
        if (it != index.slotByHash.end()) {
            auto& entry = renderer->resourcePool[it->second];
            if (entry.path && wcscmp(entry.path, path) == 0)
                found = &entry;
        }
    }
    return found;
}

void RememberSlot(const D3DRenderer* renderer, const wchar_t* path, std::size_t slot) {
    // Pure cache: an allocation failure just leaves the linear scan in
    // charge, so never let it escape into rendering or loading.
    try {
        auto& index = Index();
        if (index.owner != renderer) {
            index.slotByHash.clear();
            index.owner = renderer;
        }
        if (index.slotByHash.empty())
            index.slotByHash.reserve(1024);
        index.slotByHash[PathHash(path)] = slot;
    } catch (...) {
    }
}

void ForgetIndex(const D3DRenderer* renderer) {
    auto& index = Index();
    if (index.owner == renderer) {
        index.slotByHash.clear();
        index.owner = nullptr;
    }
}

void ReleaseTexture(ResourcePoolEntry& entry) {
    ReleaseResource(entry.texture);
    entry.rgb[0] = entry.rgb[1] = entry.rgb[2] = 0;
}

bool LoadTexture(IDirect3DDevice9* device, const wchar_t* path, ResourcePoolEntry& entry) {
    ReleaseTexture(entry);
    D3DXIMAGE_INFO info{};
    Microsoft::WRL::ComPtr<IDirect3DTexture9> texture;
    const auto load = [&](DWORD usage) {
        const HRESULT hr = d3dx::Api::fromFileExW(
            device, path, kDefault, kDefault, 1, usage, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
            kDefault, kDefault, 0, &info, nullptr, texture.ReleaseAndGetAddressOf());
        // MMHack sees each D3DX call, including failures and the first 1x1 texture.
        mme::RecordTexture(path, texture.Get());
        return hr;
    };

    HRESULT hr = load(D3DUSAGE_AUTOGENMIPMAP);
    if (hr == S_OK && info.Width == 1 && info.Height == 1)
        hr = load(0);
    if (hr != S_OK)
        hr = load(0);
    if (hr != S_OK || !texture)
        return false;

    entry.texture = texture.Detach();
    ReadTextureSample(*entry.texture, info.Height, entry.rgb);
    return true;
}

} // namespace

const ResourcePoolEntry* D3DRenderer::FindTextureEntry(const wchar_t* path) const {
    if (const auto* entry = FindIndexed(this, path))
        return entry;
    const auto* entry = FindTextureSlot(resourcePool, path);
    if (!entry || !entry->path)
        return nullptr;
    RememberSlot(this, path, static_cast<std::size_t>(entry - resourcePool));
    return entry;
}

int LoadTextureShared(D3DRenderer* renderer, const wchar_t* path) {
    if (FindIndexed(renderer, path))
        return 1;
    auto* entry = FindTextureSlot(renderer->resourcePool, path);
    if (!entry)
        return 0;
    if (entry->path) {
        RememberSlot(renderer, path, static_cast<std::size_t>(entry - renderer->resourcePool));
        return 1;
    }
    if (!LoadTexture(renderer->device, path, *entry))
        return 0;
    entry->path = _wcsdup(path);
    if (!entry->path) {
        ReleaseTexture(*entry);
        return 0;
    }
    RememberSlot(renderer, path, static_cast<std::size_t>(entry - renderer->resourcePool));
    return 1;
}

void ReloadTextureCache(D3DRenderer* renderer) {
    for (auto& entry : renderer->resourcePool) {
        if (!entry.path)
            break;
        // A failed reload leaves the path in the contiguous lookup table.
        LoadTexture(renderer->device, entry.path, entry);
    }
}

void D3DRenderer::ClearTextureCache() {
    ForgetIndex(this);
    for (auto& entry : resourcePool) {
        ReleaseTexture(entry);
        std::free(std::exchange(entry.path, nullptr));
    }
}

} // namespace mikudancestudio
