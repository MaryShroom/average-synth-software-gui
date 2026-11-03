// MP3 and Ogg Vorbis writers for the audio export. The encoders are not linked in: the program asks the system for libmp3lame /
// libvorbisenc when the first .mp3 / .ogg is exported (dlopen), so the build needs no extra packages and the licences stay with the
// libraries. When one is missing, available() says which package to install. Header-only, no dependency on the rest of the program.
#pragma once

#include <dlfcn.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

namespace lossy {

enum Codec { MP3 = 1, OGG = 2 };

// ---- the pieces of the libraries' C interfaces used here (stable for many years; the big state structs are kept opaque)
struct OggPage { unsigned char* header; long header_len; unsigned char* body; long body_len; };
struct Opaque { alignas(16) unsigned char b[1024]; };            // larger than ogg_stream_state / vorbis_dsp_state / vorbis_block / ogg_packet
struct OpaqueBig { alignas(16) unsigned char b[2048]; };

struct Libs {
    void *lame = nullptr, *venc = nullptr, *vorbis = nullptr, *ogg = nullptr;
    // lame
    void* (*lame_init)() = nullptr;
    int  (*lame_set_in_samplerate)(void*, int) = nullptr;
    int  (*lame_set_out_samplerate)(void*, int) = nullptr;
    int  (*lame_set_num_channels)(void*, int) = nullptr;
    int  (*lame_set_brate)(void*, int) = nullptr;
    int  (*lame_set_mode)(void*, int) = nullptr;
    int  (*lame_set_quality)(void*, int) = nullptr;
    int  (*lame_set_bWriteVbrTag)(void*, int) = nullptr;
    int  (*lame_init_params)(void*) = nullptr;
    int  (*lame_encode_buffer_interleaved_ieee_float)(void*, const float*, int, unsigned char*, int) = nullptr;
    int  (*lame_encode_flush)(void*, unsigned char*, int) = nullptr;
    int  (*lame_close)(void*) = nullptr;
    void (*id3tag_init)(void*) = nullptr;
    void (*id3tag_add_v2)(void*) = nullptr;
    void (*id3tag_v2_only)(void*) = nullptr;
    void (*id3tag_set_title)(void*, const char*) = nullptr;
    void (*id3tag_set_comment)(void*, const char*) = nullptr;
    // vorbis / ogg
    void (*vorbis_info_init)(void*) = nullptr;
    void (*vorbis_info_clear)(void*) = nullptr;
    int  (*vorbis_encode_init)(void*, long, long, long, long, long) = nullptr;
    int  (*vorbis_analysis_init)(void*, void*) = nullptr;
    void (*vorbis_comment_init)(void*) = nullptr;
    void (*vorbis_comment_add_tag)(void*, const char*, const char*) = nullptr;
    void (*vorbis_comment_clear)(void*) = nullptr;
    int  (*vorbis_analysis_headerout)(void*, void*, void*, void*, void*) = nullptr;
    float** (*vorbis_analysis_buffer)(void*, int) = nullptr;
    int  (*vorbis_analysis_wrote)(void*, int) = nullptr;
    int  (*vorbis_analysis_blockout)(void*, void*) = nullptr;
    int  (*vorbis_analysis)(void*, void*) = nullptr;
    int  (*vorbis_bitrate_addblock)(void*) = nullptr;
    int  (*vorbis_bitrate_flushpacket)(void*, void*) = nullptr;
    int  (*vorbis_block_init)(void*, void*) = nullptr;
    int  (*vorbis_block_clear)(void*) = nullptr;
    void (*vorbis_dsp_clear)(void*) = nullptr;
    int  (*ogg_stream_init)(void*, int) = nullptr;
    int  (*ogg_stream_packetin)(void*, void*) = nullptr;
    int  (*ogg_stream_flush)(void*, OggPage*) = nullptr;
    int  (*ogg_stream_pageout)(void*, OggPage*) = nullptr;
    int  (*ogg_stream_clear)(void*) = nullptr;
    bool lame_ok = false, ogg_ok = false;
};

inline Libs& libs() {
    static Libs L;
    static bool tried = false;
    if (tried) return L;
    tried = true;
    auto open = [](std::initializer_list<const char*> names) -> void* {
        for (const char* n : names) if (void* h = dlopen(n, RTLD_NOW | RTLD_LOCAL)) return h;
        return nullptr;
    };
    L.lame = open({ "libmp3lame.so.0", "libmp3lame.so" });
    if (L.lame) {
        bool ok = true;
#define LS(name) do { L.name = reinterpret_cast<decltype(L.name)>(dlsym(L.lame, #name)); if (!L.name) ok = false; } while (0)
        LS(lame_init); LS(lame_set_in_samplerate); LS(lame_set_out_samplerate); LS(lame_set_num_channels); LS(lame_set_brate); LS(lame_set_mode);
        LS(lame_set_quality); LS(lame_set_bWriteVbrTag); LS(lame_init_params); LS(lame_encode_buffer_interleaved_ieee_float); LS(lame_encode_flush);
        LS(lame_close); LS(id3tag_init); LS(id3tag_add_v2); LS(id3tag_v2_only); LS(id3tag_set_title); LS(id3tag_set_comment);
#undef LS
        L.lame_ok = ok;
    }
    L.ogg = open({ "libogg.so.0", "libogg.so" });
    L.vorbis = open({ "libvorbis.so.0", "libvorbis.so" });
    L.venc = open({ "libvorbisenc.so.2", "libvorbisenc.so" });
    if (L.ogg && L.vorbis && L.venc) {
        bool ok = true;
#define LV(name, lib) do { L.name = reinterpret_cast<decltype(L.name)>(dlsym(L.lib, #name)); if (!L.name) ok = false; } while (0)
        LV(vorbis_info_init, vorbis); LV(vorbis_info_clear, vorbis); LV(vorbis_encode_init, venc); LV(vorbis_analysis_init, vorbis);
        LV(vorbis_comment_init, vorbis); LV(vorbis_comment_add_tag, vorbis); LV(vorbis_comment_clear, vorbis); LV(vorbis_analysis_headerout, vorbis);
        LV(vorbis_analysis_buffer, vorbis); LV(vorbis_analysis_wrote, vorbis); LV(vorbis_analysis_blockout, vorbis); LV(vorbis_analysis, vorbis);
        LV(vorbis_bitrate_addblock, vorbis); LV(vorbis_bitrate_flushpacket, vorbis); LV(vorbis_block_init, vorbis); LV(vorbis_block_clear, vorbis);
        LV(vorbis_dsp_clear, vorbis); LV(ogg_stream_init, ogg); LV(ogg_stream_packetin, ogg); LV(ogg_stream_flush, ogg); LV(ogg_stream_pageout, ogg);
        LV(ogg_stream_clear, ogg);
#undef LV
        L.ogg_ok = ok;
    }
    return L;
}

// True when the codec can be used here; otherwise why (names the package to install).
inline bool available(int codec, std::string* why = nullptr) {
    const Libs& L = libs();
    const bool ok = codec == MP3 ? L.lame_ok : L.ogg_ok;
    if (!ok && why) *why = codec == MP3 ? "MP3 needs the LAME library: install libmp3lame0 (Fedora: lame-libs, Arch: lame)"
                                        : "Ogg needs libvorbis: install libvorbisenc2 and libvorbis0a (Fedora: libvorbis, Arch: libvorbis)";
    return ok;
}

// Lossy files stay at 48 kHz or below (an MP3 cannot be higher, and libvorbis has no bit rate setup for 88.2 / 96 kHz).
inline int max_rate(int rate) { return rate > 48000 ? 48000 : rate; }

class Writer {
public:
    ~Writer() { close(false); }

    // kbps: constant bit rate (MP3) / nominal bit rate (Vorbis). title: the file name; comment: this program.
    bool open(int codec, const std::string& path, int rate, int kbps, const std::string& title, const std::string& comment) {
        close(false);
        if (!available(codec)) return false;
        codec_ = codec;  rate_ = rate;
        f_ = std::fopen(path.c_str(), "wb");
        if (!f_) return false;
        const Libs& L = libs();
        if (codec == MP3) {
            lame_ = L.lame_init();
            if (!lame_) return fail();
            L.lame_set_in_samplerate(lame_, rate);
            L.lame_set_out_samplerate(lame_, rate);
            L.lame_set_num_channels(lame_, 2);
            L.lame_set_mode(lame_, 1);                           // joint stereo
            L.lame_set_brate(lame_, kbps);
            L.lame_set_quality(lame_, 2);                        // 0 = best / slowest, 2 = near best
            L.lame_set_bWriteVbrTag(lame_, 0);                   // no Xing header: it would need seeking back
            L.id3tag_init(lame_);
            L.id3tag_v2_only(lame_);
            L.id3tag_add_v2(lame_);
            L.id3tag_set_title(lame_, title.c_str());
            L.id3tag_set_comment(lame_, comment.c_str());
            if (L.lame_init_params(lame_) < 0) return fail();
            return true;
        }
        st_ = new Opaque; dsp_ = new Opaque; blk_ = new Opaque; pk_ = new Opaque; vi_ = new Opaque; vc_ = new Opaque;
        std::memset(st_, 0, sizeof(Opaque)); std::memset(dsp_, 0, sizeof(Opaque)); std::memset(blk_, 0, sizeof(Opaque));
        std::memset(pk_, 0, sizeof(Opaque)); std::memset(vi_, 0, sizeof(Opaque)); std::memset(vc_, 0, sizeof(Opaque));
        L.vorbis_info_init(vi_);
        vorbis_inited_ = true;
        if (L.vorbis_encode_init(vi_, 2, rate, -1, (long)kbps * 1000, -1) != 0) return fail();
        L.vorbis_comment_init(vc_);
        L.vorbis_comment_add_tag(vc_, "TITLE", title.c_str());
        L.vorbis_comment_add_tag(vc_, "ENCODER", comment.c_str());
        L.vorbis_analysis_init(dsp_, vi_);
        L.vorbis_block_init(dsp_, blk_);
        L.ogg_stream_init(st_, (int)(std::time(nullptr) ^ 0x5a5a5a5a) & 0x7fffffff);
        stream_inited_ = true;
        Opaque h1, h2, h3;
        std::memset(&h1, 0, sizeof h1); std::memset(&h2, 0, sizeof h2); std::memset(&h3, 0, sizeof h3);
        L.vorbis_analysis_headerout(dsp_, vc_, &h1, &h2, &h3);
        L.ogg_stream_packetin(st_, &h1);
        L.ogg_stream_packetin(st_, &h2);
        L.ogg_stream_packetin(st_, &h3);
        OggPage pg;
        while (L.ogg_stream_flush(st_, &pg) != 0) if (!write_page(pg)) return false;
        return true;
    }

    // Interleaved stereo float, scaled by gain; written to the file as it is encoded.
    bool write(const float* in, int frames, float gain) {
        if (!f_ || failed_) return false;
        const Libs& L = libs();
        if (codec_ == MP3) {
            buf_.resize((size_t)(1.25 * frames) + 7200);
            tmp_.resize((size_t)frames * 2);
            for (int i = 0; i < frames * 2; ++i) tmp_[(size_t)i] = std::clamp(in[i] * gain, -1.0f, 1.0f);
            const int n = L.lame_encode_buffer_interleaved_ieee_float(lame_, tmp_.data(), frames, buf_.data(), (int)buf_.size());
            if (n < 0) { failed_ = true; return false; }
            if (n > 0 && std::fwrite(buf_.data(), 1, (size_t)n, f_) != (size_t)n) { failed_ = true; return false; }
            return true;
        }
        int done = 0;
        while (done < frames) {
            const int chunk = std::min(frames - done, 4096);
            float** b = L.vorbis_analysis_buffer(dsp_, chunk);
            for (int i = 0; i < chunk; ++i) {
                b[0][i] = std::clamp(in[2 * (done + i)] * gain, -1.0f, 1.0f);
                b[1][i] = std::clamp(in[2 * (done + i) + 1] * gain, -1.0f, 1.0f);
            }
            L.vorbis_analysis_wrote(dsp_, chunk);
            if (!drain()) { failed_ = true; return false; }
            done += chunk;
        }
        return true;
    }

    // Writes what is left and closes the file. ok = false throws the rest away (the caller deletes the file).
    bool close(bool ok) {
        bool good = ok && !failed_ && f_;
        const Libs& L = libs();
        if (f_ && good) {
            if (codec_ == MP3 && lame_) {
                buf_.resize(8192);
                const int n = L.lame_encode_flush(lame_, buf_.data(), (int)buf_.size());
                if (n < 0 || (n > 0 && std::fwrite(buf_.data(), 1, (size_t)n, f_) != (size_t)n)) good = false;
            } else if (codec_ == OGG && stream_inited_) {
                L.vorbis_analysis_wrote(dsp_, 0);                // end of stream
                if (!drain()) good = false;
            }
        }
        if (lame_) { L.lame_close(lame_);  lame_ = nullptr; }
        if (stream_inited_) { L.ogg_stream_clear(st_);  L.vorbis_block_clear(blk_);  L.vorbis_dsp_clear(dsp_);  L.vorbis_comment_clear(vc_);  stream_inited_ = false; }
        if (vorbis_inited_) { L.vorbis_info_clear(vi_);  vorbis_inited_ = false; }
        delete st_; delete dsp_; delete blk_; delete pk_; delete vi_; delete vc_;
        st_ = dsp_ = blk_ = pk_ = vi_ = vc_ = nullptr;
        if (f_) { if (std::fclose(f_) != 0) good = false;  f_ = nullptr; }
        failed_ = false;
        return good;
    }

private:
    bool fail() { close(false);  return false; }
    bool write_page(const OggPage& pg) {
        return std::fwrite(pg.header, 1, (size_t)pg.header_len, f_) == (size_t)pg.header_len &&
               std::fwrite(pg.body, 1, (size_t)pg.body_len, f_) == (size_t)pg.body_len;
    }
    bool drain() {
        const Libs& L = libs();
        while (L.vorbis_analysis_blockout(dsp_, blk_) == 1) {
            L.vorbis_analysis(blk_, nullptr);
            L.vorbis_bitrate_addblock(blk_);
            while (L.vorbis_bitrate_flushpacket(dsp_, pk_) != 0) {
                L.ogg_stream_packetin(st_, pk_);
                OggPage pg;
                while (L.ogg_stream_pageout(st_, &pg) != 0) if (!write_page(pg)) return false;
            }
        }
        return true;
    }

    int codec_ = 0, rate_ = 44100;
    FILE* f_ = nullptr;
    bool failed_ = false, vorbis_inited_ = false, stream_inited_ = false;
    void* lame_ = nullptr;
    Opaque *st_ = nullptr, *dsp_ = nullptr, *blk_ = nullptr, *pk_ = nullptr, *vi_ = nullptr, *vc_ = nullptr;
    std::vector<unsigned char> buf_;
    std::vector<float> tmp_;
};

}  // namespace lossy
