// "Keep CPU awake": a light helper thread keeps a core busy for a share of the time, so the processor's frequency governor does not clock the cores
// down while the program idles (the window redraws only 10 times a second with Power save on) and then too slowly when the sound needs the speed.
// The thread runs with the lowest scheduling priority (SCHED_IDLE, else nice 19) so it never takes time from the audio thread or the window:
// it only makes the core look busy. Costs power (up to one core's worth at 100 %).
#pragma once

// cores: how many helper threads, 1 .. 8; 0 = one on every core of the computer, each kept on its own core (the CPU governor of Linux sets the clock of each core
// from how busy that core is, so a core the audio thread lands on needs to be warm too).
void cpu_awake_update(bool on, int duty_percent, int cores = 1);   // GUI thread, cheap, every loop: starts / stops the threads and sets the duty (10..100 %)
int  cpu_awake_core_count();                                        // the cores of this computer
void cpu_awake_stop();                                 // at exit: stops the thread and waits for it
bool cpu_awake_running();
