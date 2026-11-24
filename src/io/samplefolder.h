// The samples folder: a sample put on a pad is copied into ~/AverageSynthSoftware/samples/ and the pad uses the copy, so the sounds stay
// with the program even when the original is moved or deleted. Header-only, no ImGui (tested on its own).
//
//   smpdir::dir()          the folder ($HOME/AverageSynthSoftware/samples; empty when there is no $HOME)
//   smpdir::inside(p)      p already is in that folder (nothing to copy)
//   smpdir::free_name(...) a file name that is not taken: "kick.wav", then "kick (2).wav", "kick (3).wav" ...
//   smpdir::find_identical(folder, src)  a file in the folder with the same bytes (Collect samples reuses it)
//   smpdir::Copier         one background copy at a time with a progress fraction and Cancel; the file is written as "<name>.part"
//                          and renamed when complete, so a half copy never looks like a sample
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace smpdir {

namespace fs = std::filesystem;

inline fs::path dir() {
    const char* h = std::getenv("HOME");
    if (!h || !*h) return fs::path();
    return fs::path(h) / "AverageSynthSoftware" / "samples";
}

inline bool inside(const fs::path& p) {
    const fs::path d = dir();
    if (d.empty()) return false;
    if (!p.has_parent_path()) return !p.empty();                    // a bare name is a file of the samples folder
    std::error_code ec;
    const fs::path a = fs::weakly_canonical(p.parent_path(), ec);
    if (ec) return false;
    const fs::path b = fs::weakly_canonical(d, ec);
    return !ec && a == b;
}

inline std::string free_name(const fs::path& folder, const std::string& filename) {
    auto taken = [&](const std::string& n) {
        std::error_code ec;
        return fs::exists(folder / n, ec) || fs::exists(folder / (n + ".part"), ec);
    };
    if (!taken(filename)) return filename;
    const fs::path f(filename);
    const std::string stem = f.stem().string(), ext = f.extension().string();
    for (int i = 2; i < 10000; ++i) {
        const std::string n = stem + " (" + std::to_string(i) + ")" + ext;
        if (!taken(n)) return n;
    }
    return filename;
}

// A file in `folder` that has the same bytes as `src` (looked for by size first, so only likely files are read); empty when there is none.
inline fs::path find_identical(const fs::path& folder, const fs::path& src) {
    std::error_code ec;
    const auto size = fs::file_size(src, ec);
    if (ec || !fs::is_directory(folder, ec)) return fs::path();
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_regular_file(e2) || it->path().extension() == ".part") continue;
        if (fs::equivalent(it->path(), src, e2)) continue;                     // not the file itself
        if (it->file_size(e2) != size || e2) continue;
        std::ifstream a(src, std::ios::binary), b(it->path(), std::ios::binary);
        if (!a || !b) continue;
        char x[65536], y[65536];
        bool same = true;
        while (same && a) {
            a.read(x, sizeof x);  const std::streamsize n = a.gcount();
            b.read(y, n);
            if (b.gcount() != n || std::memcmp(x, y, (size_t)n) != 0) same = false;
            if (n < (std::streamsize)sizeof x) break;
        }
        if (same) return it->path();
    }
    return fs::path();
}

class Copier {
public:
    enum State { IDLE = 0, RUNNING, DONE, FAILED, CANCELLED };

    ~Copier() { join(); }

    // Starts copying src into the samples folder under a free name. false (and err) when it could not start; nothing is running then.
    bool start(const fs::path& src, int bank, int idx, std::string& err) {
        if (state_ == RUNNING) { err = "Still copying " + src_.filename().string();  return false; }
        join();
        const fs::path d = dir();
        if (d.empty()) { err = "No home folder for the samples folder";  return false; }
        std::error_code ec;
        fs::create_directories(d, ec);
        if (ec) { err = "Can't create " + d.string();  return false; }
        const auto size = fs::file_size(src, ec);
        if (ec) { err = "Can't read " + src.filename().string();  return false; }
        src_ = src;  dst_ = d / free_name(d, src.filename().string());  bank_ = bank;  idx_ = idx;
        total_ = size;  done_ = 0;  cancel_ = false;  error_.clear();
        state_ = RUNNING;
        th_ = std::thread([this] { run(); });
        return true;
    }

    int  state() const { return state_; }
    bool running() const { return state_ == RUNNING; }
    double fraction() const { const uint64_t t = total_; return t == 0 ? 1.0 : (double)done_ / (double)t; }
    void cancel() { cancel_ = true; }
    const fs::path& src() const { return src_; }
    const fs::path& dst() const { return dst_; }
    const std::string& error() const { return error_; }          // valid once the state is FAILED
    int bank() const { return bank_; }
    int idx() const { return idx_; }
    // After DONE / FAILED / CANCELLED has been taken care of.
    void finish() { join();  state_ = IDLE; }
    void join() { if (th_.joinable()) th_.join(); }

private:
    void run() {
        std::error_code ec;
        fs::path part = dst_;  part += ".part";
        bool ok = true;
        {
            std::ifstream in(src_, std::ios::binary);
            std::ofstream out(part, std::ios::binary | std::ios::trunc);
            if (!in || !out) { error_ = "Can't copy " + src_.filename().string();  ok = false; }
            std::vector<char> buf(256 * 1024);
            while (ok && in) {
                in.read(buf.data(), (std::streamsize)buf.size());
                const std::streamsize n = in.gcount();
                if (n <= 0) break;
                out.write(buf.data(), n);
                if (!out) { error_ = "Can't write " + dst_.filename().string() + " (disk full?)";  ok = false;  break; }
                done_ += (uint64_t)n;
                if (cancel_) break;
            }
            if (ok && !cancel_ && in.bad()) { error_ = "Can't read " + src_.filename().string();  ok = false; }
            if (ok) { out.flush();  if (!out) { error_ = "Can't write " + dst_.filename().string();  ok = false; } }
        }
        if (!ok) { fs::remove(part, ec);  state_ = FAILED;  return; }
        if (cancel_) { fs::remove(part, ec);  state_ = CANCELLED;  return; }
        fs::rename(part, dst_, ec);
        if (ec) { fs::remove(part, ec);  error_ = "Can't write " + dst_.filename().string();  state_ = FAILED;  return; }
        done_ = total_.load();
        state_ = DONE;
    }

    std::atomic<int> state_{ IDLE };
    std::atomic<uint64_t> done_{ 0 }, total_{ 0 };
    std::atomic<bool> cancel_{ false };
    fs::path src_, dst_;
    std::string error_;
    int bank_ = 0, idx_ = 0;
    std::thread th_;
};

}  // namespace smpdir
