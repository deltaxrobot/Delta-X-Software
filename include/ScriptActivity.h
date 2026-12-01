#pragma once
#include <atomic>

// Process-wide activity accounting without a dependency on the desktop singleton.
namespace ScriptActivity {
inline std::atomic_int active{0};
inline void started() { active.fetch_add(1, std::memory_order_relaxed); }
inline void finished()
{
    int value = active.load(std::memory_order_relaxed);
    while (value > 0 && !active.compare_exchange_weak(value, value - 1, std::memory_order_relaxed)) {}
}
inline int count() { return active.load(std::memory_order_relaxed); }
class Ticket final {
public:
    Ticket() = default;
    Ticket(const Ticket&) = delete;
    Ticket& operator=(const Ticket&) = delete;
    ~Ticket() { finish(); }
    void start() { if (!running) { started(); running = true; } }
    void finish() { if (running) { finished(); running = false; } }
private:
    bool running = false; // Accessed only on the owning script worker.
};
}
