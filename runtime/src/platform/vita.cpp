// PS Vita adapters (arm-vita-eabi): compact guest memory, newlib files, ux0:data/MotoRCR97 paths.
#include <dirent.h>
#include <fcntl.h>
#include <malloc.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>

#include <psp2/io/stat.h>
#include <psp2/kernel/threadmgr.h>

#include "buffered_file.h"
#include "platform.h"
#include "runtime.h"

// VitaSDK crt0 reads this symbol to size the newlib C/C++ heap (96 MB covers the 32 MB compact
// guest space + runtime allocations while leaving ample RAM for vitaGL's GPU pools).
extern "C" {
unsigned int _newlib_heap_size_user = 96 * 1024 * 1024;
}

namespace plat {

namespace {

// No 4 GB virtual reservation on 32-bit ARM: one contiguous zeroed block (compact layout, runtime.h).
class VitaVirtualMemory final : public VirtualMemory {
public:
    uint8_t *reserve(uint64_t size) override {
        if (size > 0xFFFFFFFFull) return nullptr;
        void *p = memalign(64, static_cast<size_t>(size));
        if (p) memset(p, 0, static_cast<size_t>(size));
        return static_cast<uint8_t *>(p);
    }
    bool commit(void *, uint64_t) override { return true; }
    bool make_inaccessible(void *, uint64_t) override { return true; }
};

int game_thread(SceSize, void *argp) {
    void (*fn)() = *static_cast<void (**)()>(argp);
    fn();
    return 0;
}

struct SamplerArgs {
    uint32_t interval_us;
    void (*tick)();
};

int sampler_thread(SceSize, void *argp) {
    const SamplerArgs a = *static_cast<SamplerArgs *>(argp);
    for (;;) {
        sceKernelDelayThread(a.interval_us);
        a.tick();
    }
    return 0;
}

class VitaExecution final : public Execution {
public:
    // Run guest code on a kernel thread with an explicit stack size (avoids raw $sp switching across
    // Vita OS syscalls).
    bool run_on_large_stack(uint64_t bytes, void (*fn)()) override {
        SceUID th = sceKernelCreateThread("game", game_thread, 0x10000100, static_cast<SceSize>(bytes), 0, 0, nullptr);
        if (th < 0) return false;
        sceKernelStartThread(th, sizeof fn, &fn);
        sceKernelWaitThreadEnd(th, nullptr, nullptr);
        sceKernelDeleteThread(th);
        return true;
    }

    bool start_sampler(uint32_t interval_us, void (*tick)()) override {
        static SamplerArgs args;
        args = {interval_us, tick};
        SceUID th = sceKernelCreateThread("prof_sampler", sampler_thread, 0x10000100, 0x4000, 0, 0, nullptr);
        if (th < 0) return false;
        return sceKernelStartThread(th, sizeof args, &args) >= 0;
    }
};

// Vita OS / Vita3K report crashes directly.
class VitaCrashReporter final : public CrashReporter {
public:
    void install(void (*)(const Fault &)) override {}
    void write_backtrace(FILE *) override {}
};

FileInfo info_from(const struct stat &st) {
    FileInfo i;
    i.exists = true;
    i.is_dir = S_ISDIR(st.st_mode);
    i.size = static_cast<uint64_t>(st.st_size);
    i.mtime = static_cast<int64_t>(st.st_mtime);
    return i;
}

class VitaFile final : public File {
public:
    VitaFile(int fd, std::string path, int flags)
        : fd_(fd), path_(std::move(path)), open_flags_(flags & ~(O_CREAT | O_TRUNC | O_EXCL)) {}
    ~VitaFile() override {
        if (fd_ >= 0) ::close(fd_);
    }
    int64_t read(void *dst, uint32_t n) override {
        ssize_t r = fd_ >= 0 ? ::read(fd_, dst, n) : -1;
        if (r < 0 || (r == 0 && n > 0 && ::lseek(fd_, 0, SEEK_CUR) < 0)) {
            if (reopen()) r = ::read(fd_, dst, n);
        }
        if (r > 0) pos_ += r;
        return r;
    }
    int64_t write(const void *src, uint32_t n) override {
        ssize_t r = fd_ >= 0 ? ::write(fd_, src, n) : -1;
        if (r < 0 && reopen()) r = ::write(fd_, src, n);
        if (r > 0) pos_ += r;
        return r;
    }
    int64_t seek(int64_t offset, Seek from) override {
        int whence = from == Seek::Begin ? SEEK_SET : from == Seek::Current ? SEEK_CUR : SEEK_END;
        off_t p = fd_ >= 0 ? ::lseek(fd_, static_cast<off_t>(offset), whence) : static_cast<off_t>(-1);
        if (p < 0 && reopen()) p = ::lseek(fd_, static_cast<off_t>(offset), whence);
        if (p >= 0) pos_ = static_cast<int64_t>(p);
        return p;
    }
    bool truncate_at_position() override {
        off_t pos = fd_ >= 0 ? ::lseek(fd_, 0, SEEK_CUR) : static_cast<off_t>(-1);
        if (pos < 0 && reopen()) pos = ::lseek(fd_, 0, SEEK_CUR);
        if (pos < 0) return false;
        if (::ftruncate(fd_, pos) == 0) return true;
        return reopen() && ::ftruncate(fd_, static_cast<off_t>(pos_)) == 0;
    }
    FileInfo info() override {
        struct stat st;
        if (fd_ >= 0 && ::fstat(fd_, &st) == 0) return info_from(st);
        if (reopen() && ::fstat(fd_, &st) == 0) return info_from(st);
        return FileInfo{};
    }

private:
    bool reopen() {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
        // PS Vita invalidates open ux0: file descriptors across sleep/resume, and ux0: can take
        // a brief moment to finish remounting after wakeup. Retry transparently at the saved offset.
        for (int attempt = 0; attempt < 25; ++attempt) {
            int nfd = ::open(path_.c_str(), open_flags_, 0644);
            if (nfd >= 0) {
                if (pos_ > 0 && ::lseek(nfd, static_cast<off_t>(pos_), SEEK_SET) < 0) {
                    ::close(nfd);
                    sceKernelDelayThread(100 * 1000);
                    continue;
                }
                fd_ = nfd;
                rt::log("vita: reopened file %s at offset %lld (after %d retries)\n",
                        path_.c_str(), static_cast<long long>(pos_), attempt);
                return true;
            }
            sceKernelDelayThread(100 * 1000);
        }
        rt::log("vita: failed to reopen file %s (errno=%d)\n", path_.c_str(), errno);
        return false;
    }

    int fd_;
    std::string path_;
    int open_flags_;
    int64_t pos_ = 0;
};

class VitaFileSystem final : public FileSystem {
public:
    std::unique_ptr<File> open(const std::string &path, bool rd, bool wr, Disposition disp, FileError *err) override {
        const std::string p = resolve(path);
        int flags = wr ? (rd ? O_RDWR : O_WRONLY) : O_RDONLY;
        switch (disp) {
        case Disposition::CreateNew: flags |= O_CREAT | O_EXCL; break;
        case Disposition::CreateAlways: flags |= O_CREAT | O_TRUNC; break;
        case Disposition::OpenAlways: flags |= O_CREAT; break;
        case Disposition::TruncateExisting: flags |= O_TRUNC; break;
        case Disposition::OpenExisting: break;
        }
        int fd = ::open(p.c_str(), flags, 0644);
        for (int attempt = 0; fd < 0 && (errno == ENODEV || errno == EIO) && attempt < 20; ++attempt) {
            sceKernelDelayThread(100 * 1000);
            fd = ::open(p.c_str(), flags, 0644);
        }
        if (fd < 0) {
            if (err) *err = errno == EEXIST ? FileError::Exists : errno == EACCES ? FileError::AccessDenied : FileError::NotFound;
            return nullptr;
        }
        if (err) *err = FileError::None;
        return buffered_if_read_only(std::make_unique<VitaFile>(fd, p, flags), wr);
    }
    FileInfo stat(const std::string &path) override {
        struct stat st;
        return ::stat(resolve(path).c_str(), &st) == 0 ? info_from(st) : FileInfo{};
    }
    std::vector<std::string> list_dir(const std::string &path) override {
        std::vector<std::string> names;
        const std::string p = resolve(path);
        if (DIR *d = opendir(p.c_str())) {
            while (dirent *e = readdir(d)) {
                std::string n = e->d_name;
                if (n != "." && n != "..") names.push_back(std::move(n));
            }
            closedir(d);
        }
        return names;
    }
    bool make_dir(const std::string &path) override { return mkdir(resolve(path).c_str(), 0755) == 0 || errno == EEXIST; }
    bool remove_file(const std::string &path) override { return unlink(resolve(path).c_str()) == 0; }
    bool rename(const std::string &from, const std::string &to) override {
        return ::rename(resolve(from).c_str(), resolve(to).c_str()) == 0;
    }
    bool set_current_dir(const std::string &path) override {
        std::string r = resolve(path);
        struct stat st;
        if (::stat(r.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return false;
        while (r.size() > 1 && r.back() == '/') r.pop_back();
        cwd_ = std::move(r);
        return true;
    }

private:
    std::string cwd_;

    std::string resolve(const std::string &path) const {
        if (path.empty() || path == ".") return cwd_.empty() ? "." : cwd_;
        if (path.find(':') != std::string::npos || path[0] == '/') return path;
        return cwd_.empty() ? path : cwd_ + "/" + path;
    }
};

class VitaPaths final : public HostPaths {
public:
    std::string data_dir() override { return dir(); }
    std::string log_dir() override { return dir(); }

private:
    static std::string dir() {
        static const std::string d = [] {
            sceIoMkdir("ux0:data", 0777);
            sceIoMkdir("ux0:data/MotoRCR97", 0777);
            return std::string("ux0:data/MotoRCR97");
        }();
        return d;
    }
};

class VitaHostInfo final : public HostInfo {
public:
    bool is_steam_deck() override { return false; }
    bool pad_only() override { return true; }
};

class VitaModules final : public Modules {
public:
    void *open(const std::string &, std::string *error) override {
        if (error) *error = "not supported on the PS Vita";
        return nullptr;
    }
    void *symbol(void *, const char *) override { return nullptr; }
    const char *suffix() override { return ".suprx"; }
};

}  // namespace

Host &host() {
    static VitaVirtualMemory memory;
    static VitaExecution execution;
    static VitaCrashReporter crash;
    static VitaFileSystem fs;
    static VitaPaths paths;
    static VitaHostInfo info;
    static VitaModules modules;
    static Host h{memory, execution, crash, fs, paths, info, modules};
    return h;
}

void register_launchers(const std::string &, const std::string &) {}

}  // namespace plat
