// Session log and diagnostics for the interactive app.
//
// Each run writes ~/.local/share/FuwaFuwaDance/fuwafuwadance/logs/
// mds-<date>-<time>.log (the newest 20 are kept) containing:
//   - what was loaded / saved / exported and how long it took,
//   - everything written to stderr (SDL, ffmpeg errors, missing textures...),
//   - a crash report with a stack trace (SIGSEGV, SIGABRT, uncaught exceptions),
//   - "not responding" reports: a watchdog thread notices when the main loop
//     has not finished a frame for 2 s and records what it was doing and the
//     main thread's stack, again every 5 s while it stays stuck.
#pragma once

#include <string>

namespace mds::diag {

// Starts / ends the session log.  One per process, owned by main().
class Session {
public:
    Session(int argc, char** argv);
    ~Session(); // marks the log as ended cleanly
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
};

bool Active();
std::string LogPath();      // this run's log ("" if none)
std::string LogDirectory(); // where the logs are
// The previous run's log if that run crashed or was killed (no clean end).
std::string PreviousUncleanLog();

// A timestamped line in the log (and on the terminal).  Works without a
// Session too: then it only goes to stderr.
void Write(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// Called once per main-loop iteration: proves the UI is alive.
void Heartbeat();
// Which part of the frame the main thread is in; must be a string literal.
void Phase(const char* name);

// Describes what the main thread is doing for crash / hang reports, e.g.
// "loading music song.mp3"; logs its start and how long it took.
// waitingForUser: a modal dialog, not a hang.
class Activity {
public:
    explicit Activity(std::string what, bool waitingForUser = false);
    ~Activity();
    Activity(const Activity&) = delete;
    Activity& operator=(const Activity&) = delete;

private:
    std::string what_, previous_;
    bool previousWaiting_;
    double start_;
};

} // namespace mds::diag
