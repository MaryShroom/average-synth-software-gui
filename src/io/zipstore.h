// A small .zip writer and reader without compression ("stored" entries), header-only and free of other dependencies, so it can be
// tested on its own. Any archive program opens the files it writes. The reader only understands stored entries (what the writer makes);
// a .zip that was compressed by another program is refused with a clear message. No zip64: archives and entries stay below 4 GB.
//
//   zipstore::Writer w;  w.open(path, err);  w.add_bytes("a.txt", text, err);  w.add_file("samples/k.wav", src, done, cancel, err);  w.finish(err);
//   zipstore::Reader r;  r.open(path, err);  r.entries();  r.read_text(entry, err);  r.extract(entry, dest, done, cancel, err);
#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace zipstore {

namespace fs = std::filesystem;

inline uint32_t crc32_update(uint32_t crc, const unsigned char* p, size_t n) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = true;
    }
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

struct Entry {
    std::string name;
    uint32_t crc = 0, size = 0, offset = 0;      // offset of the local header
    uint16_t method = 0;
};

namespace detail {
inline void put16(std::string& s, uint32_t v) { s.push_back((char)(v & 0xFF));  s.push_back((char)((v >> 8) & 0xFF)); }
inline void put32(std::string& s, uint32_t v) { put16(s, v & 0xFFFF);  put16(s, v >> 16); }
inline uint32_t get16(const unsigned char* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
inline uint32_t get32(const unsigned char* p) { return get16(p) | (get16(p + 2) << 16); }
inline void dos_time(uint16_t& t, uint16_t& d) {
    std::time_t now = std::time(nullptr);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    const int year = std::max(1980, tmv.tm_year + 1900);
    t = (uint16_t)((tmv.tm_hour << 11) | (tmv.tm_min << 5) | (tmv.tm_sec / 2));
    d = (uint16_t)(((year - 1980) << 9) | ((tmv.tm_mon + 1) << 5) | tmv.tm_mday);
}
}  // namespace detail

class Writer {
public:
    ~Writer() { if (out_.is_open()) abort(); }

    bool open(const fs::path& path, std::string& err) {
        path_ = path;  tmp_ = path;  tmp_ += ".part";
        out_.open(tmp_, std::ios::binary | std::ios::trunc);
        if (!out_) { err = "Can't write " + path.filename().string();  return false; }
        detail::dos_time(time_, date_);
        entries_.clear();  pos_ = 0;
        return true;
    }

    bool add_bytes(const std::string& name, const std::string& data, std::string& err) {
        if (!begin_entry(name, err)) return false;
        out_.write(data.data(), (std::streamsize)data.size());
        pos_ += data.size();
        Entry& e = entries_.back();
        e.size = (uint32_t)data.size();
        e.crc = crc32_update(0, (const unsigned char*)data.data(), data.size());
        return end_entry(err);
    }

    // `done` (optional) counts the bytes written; `cancel` (optional) stops early (false and err = "Cancelled").
    bool add_file(const std::string& name, const fs::path& src, std::atomic<uint64_t>* done, const std::atomic<bool>* cancel, std::string& err) {
        std::error_code ec;
        const auto size = fs::file_size(src, ec);
        if (ec) { err = "Can't read " + src.filename().string();  return false; }
        if (size >= 0xFFFFFFFFull) { err = src.filename().string() + " is too big for a .zip (4 GB)";  return false; }
        std::ifstream in(src, std::ios::binary);
        if (!in) { err = "Can't read " + src.filename().string();  return false; }
        if (!begin_entry(name, err)) return false;
        uint32_t crc = 0;
        uint64_t total = 0;
        std::vector<char> buf(256 * 1024);
        while (in) {
            if (cancel && cancel->load()) { err = "Cancelled";  return false; }
            in.read(buf.data(), (std::streamsize)buf.size());
            const std::streamsize n = in.gcount();
            if (n <= 0) break;
            out_.write(buf.data(), n);
            if (!out_) { err = "Can't write " + path_.filename().string() + " (disk full?)";  return false; }
            crc = crc32_update(crc, (const unsigned char*)buf.data(), (size_t)n);
            total += (uint64_t)n;
            if (done) *done += (uint64_t)n;
        }
        if (in.bad() || total != size) { err = "Can't read " + src.filename().string();  return false; }
        pos_ += total;
        entries_.back().size = (uint32_t)total;
        entries_.back().crc = crc;
        return end_entry(err);
    }

    bool finish(std::string& err) {
        std::string cd;
        for (const Entry& e : entries_) {
            detail::put32(cd, 0x02014b50);  detail::put16(cd, 20);  detail::put16(cd, 20);  detail::put16(cd, 0x0800);  detail::put16(cd, 0);
            detail::put16(cd, time_);  detail::put16(cd, date_);  detail::put32(cd, e.crc);  detail::put32(cd, e.size);  detail::put32(cd, e.size);
            detail::put16(cd, (uint32_t)e.name.size());  detail::put16(cd, 0);  detail::put16(cd, 0);  detail::put16(cd, 0);  detail::put16(cd, 0);
            detail::put32(cd, 0);  detail::put32(cd, e.offset);
            cd += e.name;
        }
        if (pos_ + cd.size() + 22 >= 0xFFFFFFFFull || entries_.size() >= 0xFFFF) { err = "The package is too big for a .zip (4 GB)";  abort();  return false; }
        std::string end;
        detail::put32(end, 0x06054b50);  detail::put16(end, 0);  detail::put16(end, 0);  detail::put16(end, (uint32_t)entries_.size());
        detail::put16(end, (uint32_t)entries_.size());  detail::put32(end, (uint32_t)cd.size());  detail::put32(end, (uint32_t)pos_);  detail::put16(end, 0);
        out_.write(cd.data(), (std::streamsize)cd.size());
        out_.write(end.data(), (std::streamsize)end.size());
        out_.flush();
        const bool ok = (bool)out_;
        out_.close();
        std::error_code ec;
        if (!ok) { fs::remove(tmp_, ec);  err = "Can't write " + path_.filename().string() + " (disk full?)";  return false; }
        fs::rename(tmp_, path_, ec);
        if (ec) { fs::remove(tmp_, ec);  err = "Can't write " + path_.filename().string();  return false; }
        return true;
    }

    void abort() {                                   // the file is not kept
        if (out_.is_open()) out_.close();
        std::error_code ec;
        fs::remove(tmp_, ec);
    }

private:
    bool begin_entry(const std::string& name, std::string& err) {
        if (pos_ >= 0xF0000000ull) { err = "The package is too big for a .zip (4 GB)";  return false; }
        Entry e;  e.name = name;  e.offset = (uint32_t)pos_;
        entries_.push_back(e);
        std::string h;
        detail::put32(h, 0x04034b50);  detail::put16(h, 20);  detail::put16(h, 0x0800);  detail::put16(h, 0);  detail::put16(h, time_);  detail::put16(h, date_);
        crc_pos_ = pos_ + 14;
        detail::put32(h, 0);  detail::put32(h, 0);  detail::put32(h, 0);  detail::put16(h, (uint32_t)name.size());  detail::put16(h, 0);
        h += name;
        out_.write(h.data(), (std::streamsize)h.size());
        pos_ += h.size();
        if (!out_) { err = "Can't write " + path_.filename().string() + " (disk full?)";  return false; }
        return true;
    }
    bool end_entry(std::string& err) {                 // the sizes and the CRC are known now: patch them into the local header
        const Entry& e = entries_.back();
        std::string p;
        detail::put32(p, e.crc);  detail::put32(p, e.size);  detail::put32(p, e.size);
        const auto here = out_.tellp();
        out_.seekp((std::streamoff)crc_pos_);
        out_.write(p.data(), (std::streamsize)p.size());
        out_.seekp(here);
        if (!out_) { err = "Can't write " + path_.filename().string();  return false; }
        return true;
    }

    std::ofstream out_;
    fs::path path_, tmp_;
    std::vector<Entry> entries_;
    uint64_t pos_ = 0, crc_pos_ = 0;
    uint16_t time_ = 0, date_ = 0;
};

class Reader {
public:
    bool open(const fs::path& path, std::string& err) {
        entries_.clear();
        path_ = path;
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in) { err = "Can't read " + path.filename().string();  return false; }
        const std::streamoff size = in.tellg();
        if (size < 22) { err = path.filename().string() + " is not a .zip file";  return false; }
        const std::streamoff tail = std::min<std::streamoff>(size, 22 + 65535);
        std::string buf((size_t)tail, '\0');
        in.seekg(size - tail);
        in.read(&buf[0], tail);
        long eocd = -1;
        for (long i = (long)tail - 22; i >= 0; --i)
            if (detail::get32((const unsigned char*)buf.data() + i) == 0x06054b50) { eocd = i; break; }
        if (eocd < 0) { err = path.filename().string() + " is not a .zip file";  return false; }
        const unsigned char* e = (const unsigned char*)buf.data() + eocd;
        const uint32_t count = detail::get16(e + 10), cd_size = detail::get32(e + 12), cd_off = detail::get32(e + 16);
        if ((uint64_t)cd_off + cd_size > (uint64_t)size) { err = path.filename().string() + " is damaged";  return false; }
        std::string cd(cd_size, '\0');
        in.seekg(cd_off);
        in.read(&cd[0], cd_size);
        if (!in) { err = path.filename().string() + " is damaged";  return false; }
        size_t p = 0;
        for (uint32_t i = 0; i < count; ++i) {
            if (p + 46 > cd.size() || detail::get32((const unsigned char*)cd.data() + p) != 0x02014b50) { err = path.filename().string() + " is damaged";  return false; }
            const unsigned char* h = (const unsigned char*)cd.data() + p;
            Entry en;
            en.method = (uint16_t)detail::get16(h + 10);
            en.crc = detail::get32(h + 16);
            const uint32_t csize = detail::get32(h + 20);
            en.size = detail::get32(h + 24);
            const uint32_t nl = detail::get16(h + 28), xl = detail::get16(h + 30), cl = detail::get16(h + 32);
            en.offset = detail::get32(h + 42);
            if (p + 46 + nl + xl + cl > cd.size()) { err = path.filename().string() + " is damaged";  return false; }
            en.name.assign(cd.data() + p + 46, nl);
            if (en.method != 0 || csize != en.size) { err = path.filename().string() + " is compressed; unpack it with an archive program, or use a package made by this program";  return false; }
            entries_.push_back(en);
            p += 46 + nl + xl + cl;
        }
        return true;
    }

    const std::vector<Entry>& entries() const { return entries_; }
    const Entry* find(const std::string& name) const { for (const Entry& e : entries_) if (e.name == name) return &e; return nullptr; }

    // Copies the entry's bytes to `dest` (checks the CRC; a bad one removes the file). `done` counts bytes, `cancel` stops.
    bool extract(const Entry& en, const fs::path& dest, std::atomic<uint64_t>* done, const std::atomic<bool>* cancel, std::string& err) const {
        std::ifstream in(path_, std::ios::binary);
        if (!in) { err = "Can't read " + path_.filename().string();  return false; }
        if (!seek_data(in, en, err)) return false;
        std::ofstream out(dest, std::ios::binary | std::ios::trunc);
        if (!out) { err = "Can't write " + dest.filename().string();  return false; }
        uint32_t crc = 0;
        uint64_t left = en.size;
        std::vector<char> buf(256 * 1024);
        std::error_code ec;
        while (left > 0) {
            if (cancel && cancel->load()) { out.close();  fs::remove(dest, ec);  err = "Cancelled";  return false; }
            const std::streamsize want = (std::streamsize)std::min<uint64_t>(left, buf.size());
            in.read(buf.data(), want);
            if (in.gcount() != want) { out.close();  fs::remove(dest, ec);  err = path_.filename().string() + " is damaged";  return false; }
            out.write(buf.data(), want);
            if (!out) { out.close();  fs::remove(dest, ec);  err = "Can't write " + dest.filename().string() + " (disk full?)";  return false; }
            crc = crc32_update(crc, (const unsigned char*)buf.data(), (size_t)want);
            left -= (uint64_t)want;
            if (done) *done += (uint64_t)want;
        }
        out.close();
        if (crc != en.crc) { fs::remove(dest, ec);  err = en.name + " is damaged (checksum)";  return false; }
        return true;
    }

    bool read_text(const Entry& en, std::string& text, std::string& err) const {
        if (en.size > 16u * 1024 * 1024) { err = en.name + " is too big";  return false; }
        std::ifstream in(path_, std::ios::binary);
        if (!in || !seek_data(in, en, err)) { if (err.empty()) err = "Can't read " + path_.filename().string();  return false; }
        text.assign(en.size, '\0');
        in.read(&text[0], en.size);
        if ((uint32_t)in.gcount() != en.size) { err = path_.filename().string() + " is damaged";  return false; }
        if (crc32_update(0, (const unsigned char*)text.data(), text.size()) != en.crc) { err = en.name + " is damaged (checksum)";  return false; }
        return true;
    }

private:
    bool seek_data(std::ifstream& in, const Entry& en, std::string& err) const {
        unsigned char h[30];
        in.seekg(en.offset);
        in.read((char*)h, 30);
        if (!in || detail::get32(h) != 0x04034b50) { err = path_.filename().string() + " is damaged";  return false; }
        in.seekg((std::streamoff)en.offset + 30 + detail::get16(h + 26) + detail::get16(h + 28));
        return (bool)in;
    }

    fs::path path_;
    std::vector<Entry> entries_;
};

}  // namespace zipstore
