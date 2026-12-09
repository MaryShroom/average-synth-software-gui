// Packages: one .zip with a project, the pad layout, every sample the pads use and (when asked) the soundfont, so a song moves to
// another computer complete. Made and opened on a background thread (progress, Cancel). Header-only, no ImGui.
//
//   package.txt        "Average Synth Software package 1", the project file's name and the soundfont's
//   <name>.asproj      the project
//   pads.txt           the pad layout; sample paths are "samples/<file>"
//   samples/<file>     the samples the pads use
//   takes/<file>       the audio takes of Rec 1 / Rec 2 (the project's "atake" lines name them)
//   soundfont/<file>   the soundfont (optional)
//
// Importing puts the samples and the takes into the samples folder (a file that is already there with the same content is reused, otherwise a free
// name is taken; the project's "atake" lines follow a renamed take), the project and the soundfont into <projects>/packages/<name>/, and hands back the pads with their new paths.
#pragma once

#include <atomic>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include "padsio.h"
#include "samplefolder.h"
#include "zipstore.h"

namespace pkg {

namespace fs = std::filesystem;

struct ExportSpec {
    fs::path zip;
    std::string project_name;       // "song.asproj"
    std::string project_text;
    PadSet pads;
    fs::path font;                  // empty: no soundfont in the package
    std::vector<std::string> take_files;   // the audio takes: names of files in take_dir (the samples folder)
    fs::path take_dir;
};

struct ImportSpec {
    fs::path zip, projects_dir, samples_dir;
};

struct ImportResult {
    fs::path project;               // the extracted .asproj
    PadSet pads;                    // the package's pads, sample paths pointing into the samples folder
    int samples_new = 0, samples_reused = 0;
    bool has_pads = false;          // the package had a pad layout
    std::string name;               // the package's file name without .zip
};

inline bool safe_name(const std::string& n) {       // a plain file name: no folders, no ".."
    return !n.empty() && n.find('/') == std::string::npos && n.find('\\') == std::string::npos && n != "." && n != ".." && n.find('\0') == std::string::npos;
}

class Job {
public:
    enum State { IDLE = 0, RUNNING, DONE, FAILED, CANCELLED };
    ~Job() { cancel();  join(); }

    bool start_export(const ExportSpec& spec, std::string& err) {
        if (state_ == RUNNING) { err = "A package is still being made";  return false; }
        join();
        if (spec.project_text.empty()) { err = "Nothing to package";  return false; }
        reset(true, spec.zip.filename().string());
        th_ = std::thread([this, spec] { run_export(spec); });
        return true;
    }
    bool start_import(const ImportSpec& spec, std::string& err) {
        if (state_ == RUNNING) { err = "A package is still being opened";  return false; }
        join();
        zipstore::Reader r;
        if (!r.open(spec.zip, err)) return false;
        reset(false, spec.zip.filename().string());
        th_ = std::thread([this, spec] { run_import(spec); });
        return true;
    }

    int  state() const { return state_; }
    bool running() const { return state_ == RUNNING; }
    bool is_export() const { return export_; }
    double fraction() const { const uint64_t t = total_; return t == 0 ? 0.0 : std::min(1.0, (double)done_ / (double)t); }
    std::string what() const { std::lock_guard<std::mutex> l(m_); return what_; }      // the file being handled
    std::string message() const { std::lock_guard<std::mutex> l(m_); return msg_; }    // the result text (DONE / FAILED / CANCELLED)
    const ImportResult& import_result() const { return res_; }
    void cancel() { cancel_ = true; }
    void finish() { join();  state_ = IDLE; }                       // after DONE / FAILED / CANCELLED has been handled
    void join() { if (th_.joinable()) th_.join(); }

private:
    void reset(bool exp, const std::string& name) {
        export_ = exp;  done_ = 0;  total_ = 0;  cancel_ = false;  res_ = ImportResult();
        { std::lock_guard<std::mutex> l(m_); what_ = name;  msg_.clear(); }
        state_ = RUNNING;
    }
    void set_what(const std::string& w) { std::lock_guard<std::mutex> l(m_);  what_ = w; }
    void end(State st, const std::string& msg) { { std::lock_guard<std::mutex> l(m_);  msg_ = msg; } state_ = st; }

    void run_export(const ExportSpec& spec) {
        std::error_code ec;
        std::string err;
        // the samples the pads use: each file once, under a name that is free inside the package
        std::vector<std::pair<std::string, fs::path>> files;           // zip name, file
        std::map<std::string, std::string> zip_of;                      // pad path -> zip name
        std::set<std::string> used;
        int missing = 0, takes_n = 0;
        for (int b = 0; b < PAD_BANKS; ++b)
            for (int i = 0; i < PAD_COUNT; ++i) {
                const Pad& p = spec.pads.pad[b][i];
                if (p.type != PAD_SAMPLE || p.path.empty() || zip_of.count(p.path)) continue;
                if (!fs::is_regular_file(p.path, ec)) { ++missing;  zip_of[p.path] = p.path;  continue; }        // kept as it was; the other computer will not find it either
                const fs::path src(p.path);
                std::string name = src.filename().string();
                for (int n = 2; used.count(name) && n < 10000; ++n) name = src.stem().string() + " (" + std::to_string(n) + ")" + src.extension().string();
                used.insert(name);
                zip_of[p.path] = "samples/" + name;
                files.push_back({ "samples/" + name, src });
            }
        int missing_takes = 0;
        {   // the audio takes (Rec 1 / Rec 2): plain files from the samples folder
            std::set<std::string> seen;
            for (const std::string& n : spec.take_files) {
                if (!safe_name(n) || !seen.insert(n).second) continue;
                const fs::path src = spec.take_dir / n;
                if (!fs::is_regular_file(src, ec)) { ++missing_takes;  continue; }
                files.push_back({ "takes/" + n, src });
                ++takes_n;
            }
        }
        uint64_t total = spec.project_text.size() + 4096;
        for (auto& f : files) total += fs::file_size(f.second, ec);
        const bool with_font = !spec.font.empty() && fs::is_regular_file(spec.font, ec);
        if (with_font) total += fs::file_size(spec.font, ec);
        total_ = total;

        zipstore::Writer w;
        if (!w.open(spec.zip, err)) { end(FAILED, err);  return; }
        std::ostringstream pt;
        pt << "Average Synth Software package 1\nproject " << spec.project_name << "\nfont " << (with_font ? spec.font.filename().string() : std::string("-")) << "\n";
        std::ostringstream pads;
        padsio::write(pads, spec.pads, [&](const std::string& path) { auto it = zip_of.find(path); return it == zip_of.end() ? path : it->second; });
        bool ok = w.add_bytes("package.txt", pt.str(), err) && w.add_bytes(spec.project_name, spec.project_text, err) && w.add_bytes("pads.txt", pads.str(), err);
        done_ += spec.project_text.size() + 4096;
        for (size_t k = 0; ok && k < files.size(); ++k) {
            set_what(files[k].second.filename().string());
            ok = w.add_file(files[k].first, files[k].second, &done_, &cancel_, err);
        }
        if (ok && with_font) { set_what(spec.font.filename().string());  ok = w.add_file("soundfont/" + spec.font.filename().string(), spec.font, &done_, &cancel_, err); }
        if (ok) ok = w.finish(err);
        if (!ok) { w.abort();  end(cancel_ ? CANCELLED : FAILED, cancel_ ? std::string("Package cancelled") : err);  return; }
        std::string m = "Package " + spec.zip.filename().string() + ": " + std::to_string(files.size() - (size_t)takes_n) + " sample(s)" + (takes_n ? ", " + std::to_string(takes_n) + " audio take(s)" : std::string()) + (with_font ? ", soundfont" : "");
        if (missing) m += ", " + std::to_string(missing) + " sample file(s) not found";
        if (missing_takes) m += ", " + std::to_string(missing_takes) + " take file(s) not found";
        end(DONE, m);
    }

    void run_import(const ImportSpec& spec) {
        std::string err;
        std::error_code ec;
        zipstore::Reader r;
        if (!r.open(spec.zip, err)) { end(FAILED, err);  return; }
        std::string head;
        const zipstore::Entry* pe = r.find("package.txt");
        if (!pe || !r.read_text(*pe, head, err) || head.rfind("Average Synth Software package", 0) != 0) {
            end(FAILED, err.empty() ? spec.zip.filename().string() + " is not an Average Synth Software package" : err);  return;
        }
        std::string project, font;
        {
            std::istringstream is(head);  std::string line;  std::getline(is, line);
            while (std::getline(is, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                if (line.rfind("project ", 0) == 0) project = line.substr(8);
                else if (line.rfind("font ", 0) == 0) font = line.substr(5);
            }
        }
        if (!safe_name(project) || !r.find(project)) { end(FAILED, "The package has no project file");  return; }
        if (font == "-" || font.empty()) font.clear();
        else if (!safe_name(font) || !r.find("soundfont/" + font)) font.clear();

        uint64_t total = 0;
        for (const zipstore::Entry& e : r.entries())
            if (e.name == project || e.name.rfind("samples/", 0) == 0 || (!font.empty() && e.name == "soundfont/" + font)) total += e.size;
        total_ = total + 1;

        // the project and the soundfont: their own folder, <projects>/packages/<package name>
        const std::string base = spec.zip.stem().string().empty() ? std::string("package") : spec.zip.stem().string();
        fs::path dest = spec.projects_dir / "packages" / base;
        for (int n = 2; fs::exists(dest, ec) && n < 1000; ++n) dest = spec.projects_dir / "packages" / (base + " (" + std::to_string(n) + ")");
        fs::create_directories(dest, ec);
        if (ec) { end(FAILED, "Can't create " + dest.string());  return; }

        auto fail = [&](const std::string& m) { fs::remove_all(dest, ec);  end(cancel_ ? CANCELLED : FAILED, cancel_ ? std::string("Opening the package cancelled") : m); };

        // the samples
        fs::create_directories(spec.samples_dir, ec);
        std::map<std::string, std::string> path_of;                      // "samples/x.wav" -> the file now in the samples folder
        std::map<std::string, std::string> take_name;                    // a take's name in the package -> its name in the samples folder
        for (const zipstore::Entry& e : r.entries()) {
            const bool is_take = e.name.rfind("takes/", 0) == 0;
            if (e.name.rfind("samples/", 0) != 0 && !is_take) continue;
            const std::string name = e.name.substr(is_take ? 6 : 8);
            if (!safe_name(name)) continue;
            set_what(name);
            const fs::path tmp = spec.samples_dir / (".pkg-" + name + ".tmp");
            if (!r.extract(e, tmp, &done_, &cancel_, err)) { fs::remove(tmp, ec);  fail(err);  return; }
            const fs::path same = smpdir::find_identical(spec.samples_dir, tmp);
            if (!same.empty()) { fs::remove(tmp, ec);  path_of[e.name] = same.string();  if (is_take) take_name[name] = same.filename().string();  ++res_.samples_reused;  continue; }
            const fs::path fin = spec.samples_dir / smpdir::free_name(spec.samples_dir, name);
            fs::rename(tmp, fin, ec);
            if (ec) { fs::remove(tmp, ec);  fail("Can't write " + fin.filename().string());  return; }
            path_of[e.name] = fin.string();  if (is_take) take_name[name] = fin.filename().string();  ++res_.samples_new;
        }
        // the project and the soundfont
        res_.project = dest / project;
        set_what(project);
        if (!r.extract(*r.find(project), res_.project, &done_, &cancel_, err)) { fail(err);  return; }
        {   // a take that got another name here: the project's "atake" lines follow it
            bool renamed = false;
            for (const auto& kv : take_name) if (kv.first != kv.second) renamed = true;
            if (renamed) {
                std::ifstream in(res_.project, std::ios::binary);
                std::stringstream all;  all << in.rdbuf();
                in.close();
                std::istringstream is(all.str());
                std::string line, out;
                while (std::getline(is, line)) {
                    if (line.rfind("atake ", 0) == 0) {
                        std::istringstream ls(line);  std::string key;  int ch = 0;  long long start = 0;
                        if (ls >> key >> ch >> start) {
                            std::string fn;  std::getline(ls >> std::ws, fn);
                            while (!fn.empty() && (fn.back() == '\r' || fn.back() == ' ')) fn.pop_back();
                            auto it = take_name.find(fn);
                            if (it != take_name.end() && it->second != fn) line = "atake " + std::to_string(ch) + " " + std::to_string(start) + " " + it->second;
                        }
                    }
                    else if ((line.rfind("sampler ", 0) == 0 || line.rfind("szone ", 0) == 0)) {                  // a channel's own sound: "... file=<name>" last on the line
                        const size_t at = line.find(" file=");
                        if (at != std::string::npos) {
                            std::string fn = line.substr(at + 6);
                            while (!fn.empty() && (fn.back() == '\r' || fn.back() == ' ')) fn.pop_back();
                            auto it = take_name.find(fn);
                            if (it != take_name.end() && it->second != fn) line = line.substr(0, at) + " file=" + it->second;
                        }
                    }
                    out += line + "\n";
                }
                std::ofstream o(res_.project, std::ios::binary | std::ios::trunc);
                o << out;
            }
        }
        if (!font.empty()) {
            set_what(font);
            if (!r.extract(*r.find("soundfont/" + font), dest / font, &done_, &cancel_, err)) { fail(err);  return; }
        }
        // the pads
        PadSet ps;
        std::string text;
        res_.name = spec.zip.stem().string();
        if (const zipstore::Entry* pd = r.find("pads.txt")) {
            if (r.read_text(*pd, text, err)) {
                res_.has_pads = true;
                std::istringstream is(text);  std::string line;
                while (std::getline(is, line)) { std::istringstream ls(line);  std::string key;  if (ls >> key) padsio::read_line(key, ls, ps); }
            }
        }
        for (int b = 0; b < PAD_BANKS; ++b)
            for (int i = 0; i < PAD_COUNT; ++i) {
                Pad& p = ps.pad[b][i];
                if (p.type != PAD_SAMPLE) continue;
                auto it = path_of.find(p.path);
                if (it != path_of.end()) p.path = it->second;
            }
        res_.pads = ps;
        if (res_.has_pads) {   // a project with recorded pad hits (or a non-default pad layout) carries its own copy of the layout: give it the pads with their paths here (the ones it was saved with are on the other PC)
            std::ifstream in(res_.project, std::ios::binary);
            std::stringstream all;  all << in.rdbuf();
            in.close();
            std::istringstream is(all.str());
            std::string line, out;  bool hits = false, layout = false;
            while (std::getline(is, line)) {
                if (line.rfind("padhit ", 0) == 0) hits = true;
                if (line.rfind("pad ", 0) == 0 || line.rfind("padsample ", 0) == 0 || line.rfind("padfx ", 0) == 0) { layout = true;  continue; }
                out += line + "\n";
            }
            if (hits || layout) {                                   // hits, or a pad layout saved without hits
                std::ostringstream os;
                padsio::write(os, ps);
                std::ofstream o(res_.project, std::ios::binary | std::ios::trunc);
                o << out << os.str();
            }
        }
        done_ = total_.load();
        end(DONE, "Opened package " + spec.zip.filename().string() + ": " + std::to_string(res_.samples_new) + " new sample(s), " + std::to_string(res_.samples_reused) + " already there");
    }

    std::atomic<int> state_{ IDLE };
    std::atomic<uint64_t> done_{ 0 }, total_{ 0 };
    std::atomic<bool> cancel_{ false };
    bool export_ = true;
    mutable std::mutex m_;
    std::string what_, msg_;
    ImportResult res_;
    std::thread th_;
};

}  // namespace pkg
