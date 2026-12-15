#include "jobserver.hpp"

#include "compile_pipeline.hpp"

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

namespace logos::compiler::jobserver {
namespace {

int  g_rfd = -1, g_wfd = -1, g_trace = -1;
bool g_inherited = false;
std::once_flag g_once;
// The bytes this process's threads hold, written back from a signal handler.
constexpr int kSlots = 1024;
std::atomic<int> g_held[kSlots];
std::atomic<bool> g_lent{false};   // the waiter's implicit token is in the pool (D5 c)
sigset_t stop_signals() {
    sigset_t s;
    sigemptyset(&s);
    for (int sig : {SIGINT, SIGTERM, SIGHUP}) sigaddset(&s, sig);
    return s;
}
// Held across every change to the pool and g_held, with the signals blocked, so a
// handler never interrupts its own thread's holder; it waits out another thread's.
// A waiting thread sleeps on the flag (futex) instead of spinning through the holder's
// pipe syscall: under callgrind's serialized threads the spin was 6-10% of a stdlib
// layer's Ir (natively ~3 spins per lock).
std::atomic_flag g_lock = ATOMIC_FLAG_INIT;
struct Locked {
    sigset_t old;
    Locked() {
        const sigset_t s = stop_signals();
        ::pthread_sigmask(SIG_BLOCK, &s, &old);
        while (g_lock.test_and_set(std::memory_order_acquire)) g_lock.wait(true, std::memory_order_relaxed);
    }
    ~Locked() {
        g_lock.clear(std::memory_order_release);
        g_lock.notify_one();
        ::pthread_sigmask(SIG_SETMASK, &old, nullptr);
    }
};

void trace(char op) {
    if (g_trace < 0) return;
    timespec ts{};
    ::clock_gettime(CLOCK_MONOTONIC, &ts);
    char b[96];
    int n = std::snprintf(b, sizeof b, "%d %ld %c %lld\n", int(::getpid()), long(::syscall(SYS_gettid)), op,
                          (long long)ts.tv_sec * 1000000000LL + ts.tv_nsec);
    if (::write(g_trace, b, size_t(n)) < 0) {}
}

void give_back_all(int sig) {
    while (g_lock.test_and_set(std::memory_order_acquire)) {}   // kept: the process is ending
    for (auto& h : g_held) {
        int b = h.exchange(-1);
        if (b >= 0) { unsigned char c = (unsigned char)b; if (::write(g_wfd, &c, 1) < 0) {} }
    }
    ::signal(sig, SIG_DFL);
    ::raise(sig);
}

void warn(const char* var, const char* val, const char* why) {
    std::fprintf(stderr, "logosc: warning: failed to connect to jobserver from environment variable `%s=\"%s\"`: %s\n"
                         "  note: the build environment is likely misconfigured\n", var, val, why);
}

// The first of LFORGE_MAKEFLAGS, MAKEFLAGS, MFLAGS that is set and non-empty, its last
// `--jobserver-auth=` (else `--jobserver-fds=`), as the jobserver crate reads them.
bool from_env() {
    for (const char* var : {"LFORGE_MAKEFLAGS", "MAKEFLAGS", "MFLAGS"}) {
        const char* v = std::getenv(var);
        if (!v || !*v) continue;
        std::string s(v);
        size_t at = s.rfind("--jobserver-auth=");
        size_t len = 17;
        if (at == std::string::npos) { at = s.rfind("--jobserver-fds="); len = 16; }
        if (at == std::string::npos) return false;
        std::string a = s.substr(at + len);
        a = a.substr(0, a.find(' '));
        if (a.rfind("fifo:", 0) == 0) {
            g_rfd = g_wfd = ::open(a.c_str() + 5, O_RDWR | O_NONBLOCK | O_CLOEXEC);
            if (g_rfd < 0) { warn(var, v, "cannot open the fifo"); return false; }
            return true;
        }
        int r = -1, w = -1;
        if (std::sscanf(a.c_str(), "%d,%d", &r, &w) != 2) { warn(var, v, "expected `fifo:PATH` or `R,W`"); return false; }
        if (r < 0 || w < 0) return false;                          // disabled, as make means it
        struct stat st{};
        if (::fstat(r, &st) != 0 || !S_ISFIFO(st.st_mode) || ::fcntl(w, F_GETFD) < 0) {
            warn(var, v, "the fds are not an open pipe"); return false;
        }
        // A new open file description of the same pipe, so O_NONBLOCK is ours alone (Linux).
        g_rfd = ::open(("/proc/self/fd/" + std::to_string(r)).c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (g_rfd < 0) { warn(var, v, "cannot reopen the pipe without blocking"); return false; }
        g_wfd = w;
        return true;
    }
    return false;
}

void init() {
    for (auto& h : g_held) h.store(-1);
    if (const char* t = std::getenv("LOGOS_JOBSERVER_TRACE"))
        g_trace = ::open(t, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
    g_inherited = from_env();
    if (g_inherited) trace('i');   // a client of the inherited pool, before any token
    if (!g_inherited) {   // rustc's Client::new(limit): a private pool, one token being ours
        int fds[2];
        if (::pipe2(fds, O_NONBLOCK | O_CLOEXEC) != 0) return;
        g_rfd = fds[0], g_wfd = fds[1];
        for (int i = 1; i < knee_workers(); ++i) { unsigned char c = '|'; if (::write(g_wfd, &c, 1) < 0) {} }
    }
    for (int sig : {SIGINT, SIGTERM, SIGHUP, SIGABRT}) {
        struct sigaction old{};
        if (::sigaction(sig, nullptr, &old) == 0 && old.sa_handler == SIG_DFL) ::signal(sig, give_back_all);
    }
}

}  // namespace

bool inherited() { std::call_once(g_once, init); return g_inherited; }

int try_acquire() {
    std::call_once(g_once, init);
    unsigned char c;
    {
        Locked l;
        if (g_rfd < 0 || ::read(g_rfd, &c, 1) != 1) return -1;
        for (auto& h : g_held) { int e = -1; if (h.compare_exchange_strong(e, int(c))) break; }
    }
    trace('+');
    return c;
}

void release(int token) {
    trace('-');
    Locked l;
    for (auto& h : g_held) { int e = token; if (h.compare_exchange_strong(e, -1)) break; }
    unsigned char c = (unsigned char)token;
    if (::write(g_wfd, &c, 1) < 0) {}
}

void block_signals() {
    const sigset_t s = stop_signals();
    ::pthread_sigmask(SIG_BLOCK, &s, nullptr);
}

void lend_implicit() {
    if (!inherited()) return;
    Locked l;
    unsigned char c = '+';
    if (::write(g_wfd, &c, 1) == 1) { g_lent = true; trace('l'); }
}

void reclaim_implicit(int polls) {
    for (; g_lent; --polls) {
        {
            Locked l;
            unsigned char c;
            if (::read(g_rfd, &c, 1) == 1) { g_lent = false; trace('r'); return; }
        }
        if (polls == 0) return;
        wait(-1);
    }
}

bool wait(int cancel_fd) {
    pollfd p[2] = {{g_rfd, POLLIN, 0}, {cancel_fd, POLLIN, 0}};
    ::poll(p, 2, cancel_fd < 0 ? 50 : -1);
    return p[1].revents != 0;
}

int serve(int argc, char** argv, int first) {
    int n = 0, cmd = -1;
    for (int i = first; i < argc && cmd < 0; ++i) {
        if (std::strcmp(argv[i], "--") == 0) cmd = i + 1;
        else if (std::strncmp(argv[i], "-j", 2) == 0) n = std::atoi(argv[i] + 2);
    }
    if (cmd < 0 || cmd >= argc) { std::fprintf(stderr, "usage: logosc --jobserver -jN -- <cmd> [args...]\n"); return 2; }
    if (n < 1) n = int(::sysconf(_SC_NPROCESSORS_ONLN));
    const char* tmp = std::getenv("TMPDIR");
    std::string path = std::string(tmp && *tmp ? tmp : "/tmp") + "/logosc-jobserver." + std::to_string(::getpid());
    ::unlink(path.c_str());
    int fd = ::mkfifo(path.c_str(), 0600) == 0 ? ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC) : -1;
    if (fd < 0) { std::perror(("logosc: --jobserver: " + path).c_str()); return 1; }
    for (int i = 1; i < n; ++i) { unsigned char c = '|'; if (::write(fd, &c, 1) < 0) {} }
    std::string auth = "-j" + std::to_string(n) + " --jobserver-auth=fifo:" + path;
    ::setenv("MAKEFLAGS", auth.c_str(), 1);         // ninja >= 1.13 and make read it
    ::setenv("LFORGE_MAKEFLAGS", auth.c_str(), 1);
    ::signal(SIGINT, SIG_IGN);                       // the terminal's ^C goes to <cmd>; we clean up after it
    pid_t pid = ::fork();
    if (pid == 0) { ::signal(SIGINT, SIG_DFL); ::execvp(argv[cmd], argv + cmd); std::perror(argv[cmd]); ::_exit(127); }
    int st = 0;
    while (pid > 0 && ::waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    ::unlink(path.c_str());
    return pid < 0 ? 1 : WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

}  // namespace logos::compiler::jobserver
