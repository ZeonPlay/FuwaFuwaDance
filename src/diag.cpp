#include "diag.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/file.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "process.hpp"
#include "raii.hpp"

#if defined(__SANITIZE_ADDRESS__)
#define FFD_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define FFD_ASAN 1
#endif
#endif

namespace fs = std::filesystem;

namespace mds::diag {
namespace {

constexpr double kStallSeconds = 2.0;    // no frame for this long = not responding
constexpr double kResampleSeconds = 5.0; // stack again while still stuck
constexpr int kMaxSamplesPerStall = 12;
constexpr int kKeepLogs = 20;
constexpr int kMaxFrames = 64;
constexpr const char* kEndMarker = "=== session end ===";

// ---- state ------------------------------------------------------------------
// The fds are plain ints on purpose: the crash handler reads them, and they
// must stay valid until the process dies (Session's destructor closes them).
int g_logFd = -1;      // this session's log file
int g_terminalFd = -1; // the original stderr (terminal), stderr itself is teed
std::string g_logPath, g_logDir, g_previousUnclean;
char g_exe[512] = "fuwafuwadance";
void* g_exeBase = nullptr; // load address of our executable (PIE)
std::mutex g_writeMutex; // one line at a time into the log

std::atomic<bool> g_active{false};
std::atomic<double> g_heartbeat{0};
std::atomic<const char*> g_phase{"starting"};
std::atomic<bool> g_waitingForUser{false};
std::mutex g_activityMutex;
std::string g_activity = "none";
char g_activityRaw[512] = "none"; // copy the crash handler can read

pthread_t g_mainThread;
int g_sampleSignal = 0;
void* g_sampleFrames[kMaxFrames];
std::atomic<int> g_sampleCount{0};
std::atomic<bool> g_sampleReady{false};

std::thread g_watchdog, g_tee;
std::mutex g_stopMutex;
std::condition_variable g_stopCv;
std::atomic<bool> g_stop{false};
int g_teeReadFd = -1;

alignas(16) char g_altStack[64 * 1024];

double Now() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}
const double g_start = Now();

// ---- async-signal-safe output -------------------------------------------------
void RawWrite(int fd, const char* text, std::size_t n) {
    while (fd >= 0 && n > 0) {
        const ssize_t w = write(fd, text, n);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return;
        }
        text += w;
        n -= static_cast<std::size_t>(w);
    }
}
void RawWrite(int fd, const char* text) { RawWrite(fd, text, std::strlen(text)); }

// Formats an unsigned number without stdio (signal handlers).
const char* Num(unsigned long v, int base, char (&buf)[32]) {
    char* p = buf + sizeof buf - 1;
    *p = '\0';
    do {
        *--p = "0123456789abcdef"[v % static_cast<unsigned long>(base)];
        v /= static_cast<unsigned long>(base);
    } while (v);
    if (base == 16) {
        *--p = 'x';
        *--p = '0';
    }
    return p;
}

void BothRaw(const char* text) {
    RawWrite(g_logFd, text);
    RawWrite(g_terminalFd, text);
}

// ---- normal output ------------------------------------------------------------
std::string Stamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    const int ms = static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000);
    std::tm tm{};
    localtime_r(&t, &tm);
    char buf[48];
    std::snprintf(buf, sizeof buf, "[%02d:%02d:%02d.%03d] ", tm.tm_hour, tm.tm_min, tm.tm_sec, ms);
    return buf;
}

// A finished line (with '\n') to the log and, if wanted, to the terminal.
void Emit(const std::string& line, bool terminal) {
    std::lock_guard<std::mutex> lock(g_writeMutex);
    RawWrite(g_logFd, line.data(), line.size());
    if (terminal)
        RawWrite(g_terminalFd >= 0 ? g_terminalFd : STDERR_FILENO, line.data(), line.size());
}

std::string CurrentActivity() {
    std::lock_guard<std::mutex> lock(g_activityMutex);
    return g_activity;
}

void SetActivity(const std::string& what, bool waiting) {
    std::lock_guard<std::mutex> lock(g_activityMutex);
    g_activity = what;
    const std::size_t n = std::min(what.size(), sizeof g_activityRaw - 1);
    // the crash handler may read this concurrently; worst case a torn string
    std::memcpy(g_activityRaw, what.data(), n);
    g_activityRaw[n] = '\0';
    g_waitingForUser.store(waiting);
}

// ---- crash handler ------------------------------------------------------------
const char* SignalName(int sig) {
    switch (sig) {
    case SIGSEGV: return "SIGSEGV (invalid memory access)";
    case SIGBUS: return "SIGBUS (bus error)";
    case SIGFPE: return "SIGFPE (arithmetic error)";
    case SIGILL: return "SIGILL (illegal instruction)";
    case SIGABRT: return "SIGABRT (abort)";
    default: return "signal";
    }
}

[[maybe_unused]] void CrashHandler(int sig, siginfo_t* info, void*) {
    static std::atomic<bool> entered{false};
    if (entered.exchange(true)) // a crash inside the report: give up
        _exit(128 + sig);
    char n[32];
    BothRaw("\n=== CRASH: ");
    BothRaw(SignalName(sig));
    BothRaw(", signal ");
    BothRaw(Num(static_cast<unsigned long>(sig), 10, n));
    if (sig == SIGSEGV || sig == SIGBUS) {
        BothRaw(", address ");
        BothRaw(Num(reinterpret_cast<unsigned long>(info ? info->si_addr : nullptr), 16, n));
    }
    BothRaw(", ");
    BothRaw(Num(static_cast<unsigned long>(Now() - g_start), 10, n));
    BothRaw(" s after start ===\nphase: ");
    BothRaw(g_phase.load());
    BothRaw("\nactivity: ");
    BothRaw(g_activityRaw);
    BothRaw("\nstack (function+offset, or +offset for: addr2line -f -C -i -e ");
    BothRaw(g_exe);
    BothRaw(" <offset>):\n");
    void* frames[kMaxFrames];
    const int count = backtrace(frames, kMaxFrames);
    backtrace_symbols_fd(frames, count, g_logFd);
    if (g_terminalFd >= 0)
        backtrace_symbols_fd(frames, count, g_terminalFd);
    BothRaw("=== end of crash report ===\n");
    if (g_logFd >= 0)
        fsync(g_logFd);
    signal(sig, SIG_DFL);
    raise(sig);
}

void SampleHandler(int) {
    const int saved = errno;
    g_sampleCount.store(backtrace(g_sampleFrames, kMaxFrames));
    g_sampleReady.store(true);
    errno = saved;
}

void InstallCrashHandlers() {
    stack_t ss{};
    ss.ss_sp = g_altStack; // so a stack overflow can still be reported
    ss.ss_size = sizeof g_altStack;
    sigaltstack(&ss, nullptr);
#ifndef FFD_ASAN // ASan reports crashes itself, better
    struct sigaction sa{};
    sa.sa_sigaction = CrashHandler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (int sig : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT})
        sigaction(sig, &sa, nullptr);
#endif
    std::set_terminate([] {
        std::string what = "unknown exception";
        if (const std::exception_ptr e = std::current_exception()) {
            try {
                std::rethrow_exception(e);
            } catch (const std::exception& x) {
                what = x.what();
            } catch (...) {
            }
        } else {
            what = "std::terminate without an exception";
        }
        Write("uncaught exception: %s", what.c_str());
        std::abort(); // -> crash report with the stack
    });

    g_sampleSignal = SIGRTMIN + 2;
    struct sigaction ss2{};
    ss2.sa_handler = SampleHandler;
    ss2.sa_flags = SA_RESTART; // interrupted syscalls continue
    sigemptyset(&ss2.sa_mask);
    sigaction(g_sampleSignal, &ss2, nullptr);
}

// ---- hang reports -------------------------------------------------------------
// Resolves return addresses to "function at file:line" with addr2line
// (binutils) for our own code; library frames keep their symbol names.
std::string Symbolize(void* const* frames, int count) {
    char** names = backtrace_symbols(frames, count);
    std::vector<std::string> lines;
    std::vector<std::string> offsets;
    std::vector<int> ours; // index of each frame that is in our executable
    for (int i = 0; i < count; ++i) {
        lines.emplace_back(names ? names[i] : "?");
        Dl_info info{};
        if (dladdr(frames[i], &info) && info.dli_fbase && info.dli_fbase == g_exeBase) {
            char buf[32];
            // a return address: look up the call instruction just before it
            const auto off = reinterpret_cast<std::uintptr_t>(frames[i]) -
                             reinterpret_cast<std::uintptr_t>(info.dli_fbase) - 1;
            std::snprintf(buf, sizeof buf, "0x%lx", static_cast<unsigned long>(off));
            offsets.emplace_back(buf);
            ours.push_back(i);
        }
    }
    std::free(names);
    if (!offsets.empty()) {
        std::vector<std::string> args = {"addr2line", "-f", "-C", "-p", "-e", g_exe};
        args.insert(args.end(), offsets.begin(), offsets.end());
        Pipe pipe;
        std::string error;
        const UniqueFd devNull = OpenForWrite("/dev/null");
        if (MakePipe(pipe, &error)) {
            ChildProcess child = Spawn(args, -1, pipe.write.get(), devNull.get(), &error);
            pipe.write.reset();
            std::string out;
            char buf[4096];
            ssize_t r;
            while ((r = read(pipe.read.get(), buf, sizeof buf)) > 0 || (r < 0 && errno == EINTR)) {
                if (r > 0)
                    out.append(buf, static_cast<std::size_t>(r));
            }
            if (child.Running() && ExitedWith(child.Wait(), 0)) {
                std::size_t pos = 0;
                for (int idx : ours) {
                    const std::size_t end = out.find('\n', pos);
                    if (end == std::string::npos)
                        break;
                    lines[static_cast<std::size_t>(idx)] = out.substr(pos, end - pos);
                    pos = end + 1;
                }
            }
        }
    }
    std::string text;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        char num[32];
        std::snprintf(num, sizeof num, "  #%-2zu ", i);
        text += num + lines[i] + "\n";
    }
    return text;
}

void SampleMainThread() {
    g_sampleReady.store(false);
    if (pthread_kill(g_mainThread, g_sampleSignal) != 0)
        return;
    const double until = Now() + 1.0;
    while (!g_sampleReady.load() && Now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (!g_sampleReady.load()) {
        Emit(Stamp() + "  (main thread did not answer the stack sample)\n", false);
        return;
    }
    // skip the frames of the sample handler itself
    const int count = g_sampleCount.load();
    int first = 0;
    while (first < count && first < 2)
        ++first;
    Emit("  main thread stack:\n" + Symbolize(g_sampleFrames + first, count - first), false);
}

void WatchdogLoop() {
    bool stalled = false;
    double stallFrom = 0, nextSample = 0;
    int samples = 0;
    std::unique_lock<std::mutex> lock(g_stopMutex);
    while (!g_stopCv.wait_for(lock, std::chrono::milliseconds(200), [] { return g_stop.load(); })) {
        const double now = Now();
        const double beat = g_heartbeat.load();
        const double gap = now - beat;
        if (g_waitingForUser.load()) {
            continue; // a modal dialog is open
        }
        if (!stalled && gap > kStallSeconds) {
            stalled = true;
            stallFrom = beat;
            samples = 1;
            Write("NOT RESPONDING: no frame for %.1f s; phase: %s; doing: %s", gap, g_phase.load(),
                  CurrentActivity().c_str());
            SampleMainThread();
            nextSample = now + kResampleSeconds;
        } else if (stalled && gap > kStallSeconds && now >= nextSample && samples < kMaxSamplesPerStall) {
            ++samples;
            Write("STILL NOT RESPONDING after %.1f s; phase: %s; doing: %s", gap, g_phase.load(),
                  CurrentActivity().c_str());
            SampleMainThread();
            nextSample = now + kResampleSeconds;
        } else if (stalled && beat > stallFrom) {
            stalled = false;
            Write("responding again (was stuck %.1f s)", beat - stallFrom);
        }
    }
}

// ---- stderr tee -----------------------------------------------------------------
void TeeLoop() {
    std::string partial;
    char buf[4096];
    auto flushLines = [&partial](bool all) {
        std::size_t pos;
        while ((pos = partial.find('\n')) != std::string::npos) {
            Emit(Stamp() + "stderr: " + partial.substr(0, pos + 1), false);
            partial.erase(0, pos + 1);
        }
        if (all && !partial.empty()) {
            Emit(Stamp() + "stderr: " + partial + "\n", false);
            partial.clear();
        }
    };
    for (;;) {
        pollfd p{g_teeReadFd, POLLIN, 0};
        const int r = poll(&p, 1, 100);
        if (r > 0) {
            const ssize_t n = read(g_teeReadFd, buf, sizeof buf);
            if (n > 0) {
                RawWrite(g_terminalFd, buf, static_cast<std::size_t>(n));
                partial.append(buf, static_cast<std::size_t>(n));
                flushLines(false);
                continue;
            }
            if (n == 0)
                break; // every writer is gone
            if (errno == EINTR || errno == EAGAIN)
                continue;
            break;
        }
        // a child process may still hold the pipe: do not wait for EOF
        if (r == 0 && g_stop.load())
            break;
    }
    flushLines(true);
}

// ---- files ---------------------------------------------------------------------
std::vector<fs::path> ExistingLogs() {
    std::vector<fs::path> logs;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(g_logDir, ec)) {
        const std::string name = e.path().filename().string();
        if (name.rfind("mds-", 0) == 0 && e.path().extension() == ".log")
            logs.push_back(e.path());
    }
    std::sort(logs.begin(), logs.end()); // names are timestamps
    return logs;
}

// The previous run's log, if it neither ended cleanly nor is still running.
std::string FindUnclean(const std::vector<fs::path>& logs) {
    if (logs.empty())
        return {};
    const fs::path& last = logs.back();
    const UniqueFd fd(open(last.c_str(), O_RDONLY | O_CLOEXEC));
    if (!fd)
        return {};
    if (flock(fd.get(), LOCK_SH | LOCK_NB) != 0)
        return {}; // another instance is running and holds it
    const off_t size = lseek(fd.get(), 0, SEEK_END);
    const off_t from = std::max<off_t>(0, size - 512);
    std::string tail(static_cast<std::size_t>(size - from), '\0');
    if (pread(fd.get(), tail.data(), tail.size(), from) < 0)
        return {};
    return tail.find(kEndMarker) == std::string::npos ? last.string() : std::string{};
}

void WriteHeader(int argc, char** argv) {
    char when[64];
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    std::strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S %z", &tm);
    std::string h = "=== FuwaFuwaDance (Linux) session log ===\n";
    h += std::string("started: ") + when + "\n";
    h += std::string("version: ") + FFD_VERSION + ", build: " + __DATE__ + " " + __TIME__ + "\n";
    h += std::string("executable: ") + g_exe + "\n";
    h += "pid: " + std::to_string(getpid()) + "\ncommand:";
    for (int i = 0; i < argc; ++i)
        h += std::string(" \"") + argv[i] + "\"";
    h += "\n";
    utsname u{};
    if (uname(&u) == 0)
        h += std::string("system: ") + u.sysname + " " + u.release + " " + u.machine + "\n";
    for (const char* var : {"XDG_SESSION_TYPE", "XDG_CURRENT_DESKTOP", "WAYLAND_DISPLAY", "DISPLAY"}) {
        if (const char* v = std::getenv(var))
            h += std::string(var) + "=" + v + "\n";
    }
    int v = SDL_GetVersion();
    h += "SDL: " + std::to_string(SDL_VERSIONNUM_MAJOR(v)) + "." + std::to_string(SDL_VERSIONNUM_MINOR(v)) + "." +
         std::to_string(SDL_VERSIONNUM_MICRO(v)) + "\n";
    if (!g_previousUnclean.empty())
        h += "previous session did not end cleanly: " + g_previousUnclean + "\n";
    h += "\n";
    Emit(h, false);
}

} // namespace

Session::Session(int argc, char** argv) {
    g_mainThread = pthread_self();
    const ssize_t n = readlink("/proc/self/exe", g_exe, sizeof g_exe - 1);
    if (n > 0)
        g_exe[n] = '\0';
    {
        Dl_info self{};
        if (dladdr(reinterpret_cast<void*>(&Heartbeat), &self))
            g_exeBase = self.dli_fbase;
        void* warm[4]; // loads libgcc now: backtrace() is not safe to load lazily in a handler
        backtrace(warm, 4);
    }
    if (const char* dir = std::getenv("FFD_LOG_DIR")) { // tests
        g_logDir = dir;
    } else if (char* pref = SDL_GetPrefPath("FuwaFuwaDance", "fuwafuwadance")) {
        g_logDir = std::string(pref) + "logs";
        SDL_free(pref);
    } else {
        const char* home = std::getenv("HOME");
        g_logDir = std::string(home ? home : "/tmp") + "/.local/share/FuwaFuwaDance/fuwafuwadance/logs";
    }
    std::error_code ec;
    fs::create_directories(g_logDir, ec);
    std::vector<fs::path> logs = ExistingLogs();
    g_previousUnclean = FindUnclean(logs);
    for (std::size_t i = 0; i + kKeepLogs - 1 < logs.size(); ++i) // room for the new one
        fs::remove(logs[i], ec);

    char name[64];
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    std::strftime(name, sizeof name, "mds-%Y%m%d-%H%M%S", &tm);
    g_logPath = g_logDir + "/" + name + "-" + std::to_string(getpid()) + ".log";
    g_logFd = open(g_logPath.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (g_logFd < 0) {
        std::fprintf(stderr, "cannot write the log %s: %s\n", g_logPath.c_str(), std::strerror(errno));
        g_logPath.clear();
        return;
    }
    flock(g_logFd, LOCK_EX); // "still running" for the next start

    // Copy stderr into the log: keep the terminal as g_terminalFd and put a
    // pipe in place of fd 2, read by the tee thread.
    g_terminalFd = fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 3);
    Pipe pipe;
    std::string error;
    if (g_terminalFd >= 0 && MakePipe(pipe, &error)) {
        std::fflush(stderr);
        dup2(pipe.write.get(), STDERR_FILENO); // fd 2 is not close-on-exec: children inherit it
        g_teeReadFd = pipe.read.release();
        g_tee = std::thread(TeeLoop);
    }

    WriteHeader(argc, argv);
    InstallCrashHandlers();
    g_heartbeat.store(Now());
    g_active.store(true);
    g_watchdog = std::thread(WatchdogLoop);
    std::fprintf(stdout, "log: %s\n", g_logPath.c_str());
}

Session::~Session() {
    if (!g_active.load())
        return;
    {
        std::lock_guard<std::mutex> lock(g_stopMutex);
        g_stop.store(true);
    }
    g_stopCv.notify_all();
    if (g_watchdog.joinable())
        g_watchdog.join();
    if (g_tee.joinable()) {
        std::fflush(stderr);
        dup2(g_terminalFd, STDERR_FILENO); // our end of the pipe closes
        g_tee.join();
        close(g_teeReadFd);
        g_teeReadFd = -1;
    }
    g_active.store(false);
    Emit(Stamp() + kEndMarker + "\n", false);
    // The handlers stay installed; they cope with closed fds (writes fail).
    std::lock_guard<std::mutex> lock(g_writeMutex);
    close(g_logFd); // also drops the lock
    g_logFd = -1;
    close(g_terminalFd);
    g_terminalFd = -1;
}

bool Active() { return g_active.load(); }
std::string LogPath() { return g_logPath; }
std::string LogDirectory() { return g_logDir; }
std::string PreviousUncleanLog() { return g_previousUnclean; }

void Write(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char small[1024];
    va_list copy;
    va_copy(copy, ap);
    const int n = std::vsnprintf(small, sizeof small, fmt, copy);
    va_end(copy);
    std::string text;
    if (n >= 0 && static_cast<std::size_t>(n) < sizeof small) {
        text = small;
    } else if (n >= 0) {
        text.resize(static_cast<std::size_t>(n) + 1);
        std::vsnprintf(text.data(), text.size(), fmt, ap);
        text.resize(static_cast<std::size_t>(n));
    }
    va_end(ap);
    if (g_logFd < 0) {
        std::fprintf(stderr, "%s\n", text.c_str());
        return;
    }
    Emit(Stamp() + text + "\n", true);
}

void Heartbeat() { g_heartbeat.store(Now()); }

void Phase(const char* name) { g_phase.store(name); }

Activity::Activity(std::string what, bool waitingForUser)
    : what_(std::move(what)), previousWaiting_(g_waitingForUser.load()), start_(Now()) {
    previous_ = CurrentActivity();
    if (g_active.load())
        Write("%s ...", what_.c_str());
    SetActivity(what_, waitingForUser);
}

Activity::~Activity() {
    SetActivity(previous_, previousWaiting_);
    if (g_active.load())
        Write("%s: done in %.2f s", what_.c_str(), Now() - start_);
    if (!previousWaiting_)
        Heartbeat(); // time spent waiting on the user is not a hang
}

} // namespace mds::diag
