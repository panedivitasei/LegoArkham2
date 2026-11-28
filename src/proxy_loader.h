#pragma once
#include <windows.h>
#include <string>
#include <cstring>

namespace proxyloader {
// DirectInput8Create of the chained proxy named in the ini, or nullptr when none is set or it won't load.
inline FARPROC Resolve(const std::string& folder, const std::string& chain) {
  // Only the proxy named in the ini is chained.
  if (chain.size() > 4 && chain.find_first_of("\\/: ") == std::string::npos &&
      _stricmp(chain.c_str(), "dinput8.dll") && _stricmp(chain.c_str() + chain.size() - 4, ".dll") == 0) {
    HMODULE module = LoadLibraryA((folder + chain).c_str());
    if (module) {
      FARPROC entry = GetProcAddress(module, "DirectInput8Create");
      if (entry) return entry;
      FreeLibrary(module);
    }
  }
  return nullptr;
}
}
