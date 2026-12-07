// draconix: the mod's own files (data/ and assets/). A zip mod's files are not unpacked: the loader extracts only the
// native DLLs (and the structure files) into the module folder, so data/dragon.rig.toml is not on disk there. They are
// read through the API's read_package_file, which serves a folder mod the same way. Without the API (the unit tests,
// which run on the source folder) the module folder is read directly.
#pragma once
#include <cstdint>
#include <string>

#include "kyubu_api.h"
#include "walk.hpp"

namespace dragon {

struct Files {
    const KyubuApi* api = nullptr;   // the loader's table; null: the module folder only
    KyubuModHandle self = 0;         // this mod's handle, as read_package_file takes it
    std::string dir;                 // the module folder (the DLL's parent's parent)

    // The whole file. False when it is not there. `rel` is a path in the package: "data/dragon.rig.toml",
    // "assets/models/db-arm.cub".
    bool bytes(const std::string& rel, std::string& out) const {
        out.clear();
        if (api && api->read_package_file) {
            uint32_t n = 0;
            // NULL and 0 ask for the size only: KY_E_BUFFER, with `n` filled in
            const KyubuResult r = api->read_package_file(self, rel.c_str(), nullptr, 0, &n);
            if (r != KY_E_BUFFER) return r == KY_OK;   // an empty file in the package, or none
            out.assign(n, '\0');
            if (api->read_package_file(self, rel.c_str(), out.data(), n, &n) != KY_OK) {
                out.clear();
                return false;
            }
            out.resize(n);
            return true;
        }
        out = walk::slurp(dir + "/" + rel);
        return !out.empty();
    }

    // The whole file as text, empty when it is not there.
    std::string text(const std::string& rel) const {
        std::string s;
        bytes(rel, s);
        return s;
    }

    // A .cub model's sizes: its 12-byte header, as walk::cub_size reads it from a file on disk.
    bool cub_size(const std::string& rel, int out[3]) const {
        std::string b;
        if (!bytes(rel, b) || b.size() < 12) return false;
        const auto* h = reinterpret_cast<const unsigned char*>(b.data());
        for (int i = 0; i < 3; ++i)
            out[i] = int(h[4 * i] | h[4 * i + 1] << 8 | h[4 * i + 2] << 16 | uint32_t(h[4 * i + 3]) << 24);
        return true;
    }
};

}  // namespace dragon
