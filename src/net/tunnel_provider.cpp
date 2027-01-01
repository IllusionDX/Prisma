#include "net/tunnel_provider.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace prisma::net {

namespace {

std::string extract_trycloudflare_url(const std::string& text) {
    const std::string marker = "https://";
    size_t pos = 0;
    while ((pos = text.find(marker, pos)) != std::string::npos) {
        size_t end = pos + marker.size();
        while (end < text.size()) {
            const unsigned char c = static_cast<unsigned char>(text[end]);
            if (std::isalnum(c) || c == '-' || c == '.' || c == '_') {
                ++end;
            } else {
                break;
            }
        }
        const std::string cand = text.substr(pos, end - pos);
        if (cand.find(".trycloudflare.com") != std::string::npos) {
            return cand;
        }
        pos = end;
    }
    return {};
}

#ifdef _WIN32
std::wstring find_cloudflared_exe() {
    wchar_t found[MAX_PATH]{};
    if (SearchPathW(nullptr, L"cloudflared.exe", nullptr, MAX_PATH, found, nullptr) > 0) {
        return std::wstring(found);
    }
    wchar_t exe_dir[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exe_dir, MAX_PATH) > 0) {
        std::wstring dir(exe_dir);
        const size_t slash = dir.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            std::wstring beside = dir.substr(0, slash + 1) + L"cloudflared.exe";
            const DWORD attrs = GetFileAttributesW(beside.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                return beside;
            }
        }
    }
    return {};
}
#endif

} // namespace

CloudflareTunnelProvider::~CloudflareTunnelProvider() {
    stop();
}

bool CloudflareTunnelProvider::is_cloudflared_available() {
#ifdef _WIN32
    return !find_cloudflared_exe().empty();
#else
    return access("/usr/bin/cloudflared", X_OK) == 0 ||
           access("/usr/local/bin/cloudflared", X_OK) == 0;
#endif
}

std::string CloudflareTunnelProvider::public_url() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return public_url_;
}

std::string CloudflareTunnelProvider::last_error() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_error_;
}

bool CloudflareTunnelProvider::start(uint16_t local_port) {
    stop();
    stop_requested_.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        public_url_.clear();
        last_error_.clear();
    }

#ifdef _WIN32
    const std::wstring exe = find_cloudflared_exe();
    if (exe.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        last_error_ = "cloudflared.exe not found on PATH or beside Prisma.exe";
        state_.store(TunnelState::NotInstalled, std::memory_order_release);
        return false;
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
        std::lock_guard<std::mutex> lock(mutex_);
        last_error_ = "Failed to create pipe for cloudflared";
        state_.store(TunnelState::Error, std::memory_order_release);
        return false;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;
    si.hStdInput = nullptr;

    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exe + L"\" tunnel --no-autoupdate --url http://127.0.0.1:" +
                       std::to_wstring(local_port);
    std::wstring mutable_cmd = cmd;
    const BOOL ok = CreateProcessW(
        exe.c_str(),
        mutable_cmd.data(),
        nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW,
        nullptr, nullptr, &si, &pi);

    CloseHandle(write_pipe);
    if (!ok) {
        CloseHandle(read_pipe);
        std::lock_guard<std::mutex> lock(mutex_);
        last_error_ = "Failed to launch cloudflared process";
        state_.store(TunnelState::Error, std::memory_order_release);
        return false;
    }
    CloseHandle(pi.hThread);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        proc_handle_ = pi.hProcess;
    }
    state_.store(TunnelState::Starting, std::memory_order_release);

    reader_thread_ = std::thread([this, read_pipe]() {
        char buf[1024];
        std::string accum;
        DWORD bytes_read = 0;
        while (!stop_requested_.load(std::memory_order_acquire) &&
               ReadFile(read_pipe, buf, sizeof(buf) - 1, &bytes_read, nullptr) &&
               bytes_read > 0) {
            accum.append(buf, bytes_read);
            if (state_.load(std::memory_order_acquire) == TunnelState::Starting) {
                const std::string url = extract_trycloudflare_url(accum);
                if (!url.empty()) {
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        public_url_ = url;
                    }
                    state_.store(TunnelState::Ready, std::memory_order_release);
                }
            }
            if (accum.size() > 16384u) {
                accum.erase(0, accum.size() - 4096u);
            }
        }
        CloseHandle(read_pipe);
        if (!stop_requested_.load(std::memory_order_acquire) &&
            state_.load(std::memory_order_acquire) == TunnelState::Starting) {
            std::lock_guard<std::mutex> lock(mutex_);
            last_error_ = "cloudflared exited before publishing a tunnel URL";
            state_.store(TunnelState::Error, std::memory_order_release);
        }
    });
    return true;
#else
    int fds[2]{-1, -1};
    if (pipe(fds) != 0) {
        std::lock_guard<std::mutex> lock(mutex_);
        last_error_ = "Failed to create pipe for cloudflared";
        state_.store(TunnelState::Error, std::memory_order_release);
        return false;
    }
    const std::string url_arg = "http://127.0.0.1:" + std::to_string(local_port);
    const pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        std::lock_guard<std::mutex> lock(mutex_);
        last_error_ = "fork() failed for cloudflared";
        state_.store(TunnelState::Error, std::memory_order_release);
        return false;
    }
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        close(fds[1]);
        const char* argv[] = {"cloudflared", "tunnel", "--no-autoupdate", "--url", url_arg.c_str(), nullptr};
        execvp("cloudflared", const_cast<char* const*>(argv));
        _exit(127);
    }
    close(fds[1]);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        proc_pid_ = static_cast<int>(pid);
    }
    state_.store(TunnelState::Starting, std::memory_order_release);

    const int read_fd = fds[0];
    reader_thread_ = std::thread([this, read_fd]() {
        char buf[1024];
        std::string accum;
        ssize_t n = 0;
        while (!stop_requested_.load(std::memory_order_acquire) &&
               (n = read(read_fd, buf, sizeof(buf))) > 0) {
            accum.append(buf, static_cast<size_t>(n));
            if (state_.load(std::memory_order_acquire) == TunnelState::Starting) {
                const std::string url = extract_trycloudflare_url(accum);
                if (!url.empty()) {
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        public_url_ = url;
                    }
                    state_.store(TunnelState::Ready, std::memory_order_release);
                }
            }
            if (accum.size() > 16384u) accum.erase(0, accum.size() - 4096u);
        }
        close(read_fd);
        if (!stop_requested_.load(std::memory_order_acquire) &&
            state_.load(std::memory_order_acquire) == TunnelState::Starting) {
            std::lock_guard<std::mutex> lock(mutex_);
            last_error_ = "cloudflared not installed or exited before publishing URL";
            state_.store(TunnelState::NotInstalled, std::memory_order_release);
        }
    });
    return true;
#endif
}

void CloudflareTunnelProvider::stop() {
    stop_requested_.store(true, std::memory_order_release);
#ifdef _WIN32
    HANDLE h = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        h = static_cast<HANDLE>(proc_handle_);
        proc_handle_ = nullptr;
    }
    if (h) {
        TerminateProcess(h, 0);
        WaitForSingleObject(h, 1500);
        CloseHandle(h);
    }
#else
    int pid = -1;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pid = proc_pid_;
        proc_pid_ = -1;
    }
    if (pid > 0) {
        kill(static_cast<pid_t>(pid), SIGTERM);
        int status = 0;
        waitpid(static_cast<pid_t>(pid), &status, 0);
    }
#endif
    if (reader_thread_.joinable()) {
        reader_thread_.join();
    }
    state_.store(TunnelState::Idle, std::memory_order_release);
}

} // namespace prisma::net
