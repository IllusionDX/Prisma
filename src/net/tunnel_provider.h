#ifndef PRISMA_NET_TUNNEL_PROVIDER_H
#define PRISMA_NET_TUNNEL_PROVIDER_H

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace prisma::net {

enum class TunnelState : uint8_t {
    Idle = 0,
    Starting,
    Ready,
    NotInstalled,
    Error
};

// Optional Cloudflare Quick Tunnel provider (`cloudflared tunnel --url http://127.0.0.1:<port>`).
// Launches `cloudflared` via OS process APIs without shell interpolation, parses the
// assigned `https://<slug>.trycloudflare.com` URL from stderr, and terminates cleanly on stop.
class CloudflareTunnelProvider {
public:
    CloudflareTunnelProvider() = default;
    ~CloudflareTunnelProvider();

    CloudflareTunnelProvider(const CloudflareTunnelProvider&) = delete;
    CloudflareTunnelProvider& operator=(const CloudflareTunnelProvider&) = delete;

    bool start(uint16_t local_port);
    void stop();

    TunnelState state() const noexcept { return state_.load(std::memory_order_acquire); }
    std::string public_url() const;
    std::string last_error() const;

    static bool is_cloudflared_available();

private:
    std::atomic<TunnelState> state_{TunnelState::Idle};
    std::atomic<bool> stop_requested_{false};
    mutable std::mutex mutex_;
    std::string public_url_;
    std::string last_error_;
    std::thread reader_thread_;
    void* proc_handle_ = nullptr;
    int proc_pid_ = -1;
};

} // namespace prisma::net

#endif // PRISMA_NET_TUNNEL_PROVIDER_H
