// Process CPU / memory / frame rate, refreshed twice a second
#pragma once

#include <ctime>
#include <fstream>
#include <unistd.h>

struct Stats {
    double cpu_percent = 0.0;            // % of ONE core, all threads of this process combined
    double rss_mb = 0.0;                 // resident memory
    double fps = 0.0;                    // frames actually drawn per second (low while the window is idle)
    double last_wall = 0.0, last_cpu = 0.0;
    int frames = 0;

    static double now(clockid_t id) {
        timespec ts; clock_gettime(id, &ts);
        return ts.tv_sec + ts.tv_nsec * 1e-9;
    }

    void frame_drawn() { ++frames; }     // call once after every drawn frame

    void update() {
        double wall = now(CLOCK_MONOTONIC);
        if (last_wall == 0.0) { last_wall = wall; last_cpu = now(CLOCK_PROCESS_CPUTIME_ID); frames = 0; return; }
        if (wall - last_wall < 0.5) return;

        double cpu = now(CLOCK_PROCESS_CPUTIME_ID);
        cpu_percent = (cpu - last_cpu) / (wall - last_wall) * 100.0;
        fps = frames / (wall - last_wall);
        frames = 0;
        last_wall = wall; last_cpu = cpu;

        std::ifstream f("/proc/self/statm");   // fields are in pages: size, resident, ...
        long size = 0, resident = 0;
        if (f >> size >> resident)
            rss_mb = resident * (double)sysconf(_SC_PAGESIZE) / (1024.0 * 1024.0);
    }
};
