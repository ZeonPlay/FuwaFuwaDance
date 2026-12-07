#include "process.hpp"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <utility>

namespace mds {

ChildProcess::~ChildProcess() { Terminate(); }

ChildProcess::ChildProcess(ChildProcess&& o) noexcept : pid_(std::exchange(o.pid_, -1)) {}

ChildProcess& ChildProcess::operator=(ChildProcess&& o) noexcept {
    if (this != &o) {
        Terminate();
        pid_ = std::exchange(o.pid_, -1);
    }
    return *this;
}

int ChildProcess::Wait() noexcept {
    if (pid_ <= 0)
        return -1;
    int status = 0;
    while (waitpid(pid_, &status, 0) < 0) {
        if (errno != EINTR) {
            status = -1;
            break;
        }
    }
    pid_ = -1;
    return status;
}

int ChildProcess::Terminate() noexcept {
    if (pid_ <= 0)
        return -1;
    kill(pid_, SIGTERM);
    return Wait();
}

bool ExitedWith(int status, int code) { return status >= 0 && WIFEXITED(status) && WEXITSTATUS(status) == code; }

ChildProcess Spawn(const std::vector<std::string>& args, int stdinFd, int stdoutFd, int stderrFd,
                   std::string* error) {
    if (args.empty()) {
        if (error)
            *error = "nothing to run";
        return {};
    }
    std::vector<std::string> copy = args; // argv needs mutable char*
    std::vector<char*> argv;
    argv.reserve(copy.size() + 1);
    for (auto& a : copy)
        argv.push_back(a.data());
    argv.push_back(nullptr);

    const pid_t pid = fork();
    if (pid < 0) {
        if (error)
            *error = std::string("fork: ") + std::strerror(errno);
        return {};
    }
    if (pid == 0) {
        // child: only async-signal-safe calls from here on
        if (stdinFd >= 0)
            dup2(stdinFd, STDIN_FILENO);
        if (stdoutFd >= 0)
            dup2(stdoutFd, STDOUT_FILENO);
        if (stderrFd >= 0)
            dup2(stderrFd, STDERR_FILENO);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    return ChildProcess(pid);
}

bool MakePipe(Pipe& out, std::string* error) {
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) {
        if (error)
            *error = std::string("pipe: ") + std::strerror(errno);
        return false;
    }
    out.read.reset(fds[0]);
    out.write.reset(fds[1]);
    return true;
}

UniqueFd OpenForWrite(const std::string& path) {
    return UniqueFd(open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644));
}

} // namespace mds
