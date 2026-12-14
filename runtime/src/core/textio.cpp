#include "core/textio.h"

#include <algorithm>

#include "platform/platform.h"

namespace rt {

bool read_file(const std::string &path, std::vector<uint8_t> &data) {
    auto f = plat::host().fs.open(path, true, false, plat::Disposition::OpenExisting, nullptr);
    if (!f) return false;
    data.clear();
    uint8_t buf[16384];
    int64_t n;
    while ((n = f->read(buf, sizeof buf)) > 0) data.insert(data.end(), buf, buf + n);
    return n == 0;
}

bool read_lines(const std::string &path, std::vector<std::string> &lines) {
    std::vector<uint8_t> data;
    if (!read_file(path, data)) return false;
    lines.clear();
    std::string cur;
    for (uint8_t c : data) {
        if (c == '\n') { lines.push_back(cur); cur.clear(); }
        else cur.push_back(static_cast<char>(c));
    }
    if (!cur.empty()) lines.push_back(cur);
    return true;
}

bool write_file(const std::string &path, const std::string &data) {
    auto f = plat::host().fs.open(path, false, true, plat::Disposition::CreateAlways, nullptr);
    if (!f) return false;
    size_t off = 0;
    while (off < data.size()) {
        const uint32_t chunk = static_cast<uint32_t>(std::min<size_t>(data.size() - off, 65536));
        const int64_t w = f->write(data.data() + off, chunk);
        if (w <= 0) return false;
        off += static_cast<size_t>(w);
    }
    return true;
}

}  // namespace rt
