// Child processes (ffmpeg) with RAII: a ChildProcess that is destroyed while
// the child still runs terminates and reaps it, so no zombie is left.
#pragma once

#include <string>
#include <vector>

#include <sys/types.h>

#include "raii.hpp"

namespace mds {

class ChildProcess {
public:
    ChildProcess() noexcept = default;
    explicit ChildProcess(pid_t pid) noexcept : pid_(pid) {}
    ~ChildProcess();

    ChildProcess(ChildProcess&& o) noexcept;
    ChildProcess& operator=(ChildProcess&& o) noexcept;
    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;

    bool Running() const noexcept { return pid_ > 0; }
    // Waits for the child to exit; returns its waitpid status (-1 if none).
    int Wait() noexcept;
    // Asks the child to stop (SIGTERM) and waits for it; returns the status
    // like Wait() (a child that had already exited reports its own exit).
    int Terminate() noexcept;

private:
    pid_t pid_ = -1;
};

// Exit status helpers for ChildProcess::Wait().
bool ExitedWith(int status, int code);

// Runs args[0] from PATH with the given standard streams (-1: inherit).
// The descriptors are only borrowed; the caller keeps owning them.  All
// memory the child needs is prepared before fork(), so this is safe in a
// multithreaded program.  Returns a non-running ChildProcess on failure.
ChildProcess Spawn(const std::vector<std::string>& args, int stdinFd, int stdoutFd, int stderrFd,
                   std::string* error);

// A pipe whose two ends close on destruction (created close-on-exec).
struct Pipe {
    UniqueFd read, write;
};
bool MakePipe(Pipe& out, std::string* error);
// /dev/null or a log file to hand to Spawn.
UniqueFd OpenForWrite(const std::string& path);

} // namespace mds
