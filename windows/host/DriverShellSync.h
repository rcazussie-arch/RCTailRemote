#pragma once
#include <windows.h>
#include <d3d11.h>
#include <shlobj.h>
#include <mutex>

namespace tv {
// Some GPU drivers resolve known folders while holding the DLL loader lock.
// A concurrent shell lookup can hold the folder lock and need the loader.
// Serialize only these two native calls, never a whole probe or file operation.
inline std::mutex driverShellMutex;

inline HRESULT createAdapterDevice(IDXGIAdapter* adapter, UINT flags, ID3D11Device** device,
                                   ID3D11DeviceContext** context = nullptr) {
    std::lock_guard lock(driverShellMutex);
    return D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags,
                             nullptr, 0, D3D11_SDK_VERSION, device, nullptr, context);
}

inline HRESULT getKnownFolderPath(REFKNOWNFOLDERID id, HANDLE token, PWSTR* path) {
    std::lock_guard lock(driverShellMutex);
    return SHGetKnownFolderPath(id, 0, token, path);
}
} // namespace tv
