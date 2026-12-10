// One writer, one reader, lock-free, no allocation after construction: the audio thread's snapshots to the UI.
#pragma once
#include <atomic>
#include <cstdint>

namespace deeko {

template <class T> class TripleBuffer {
public:
    // Writer thread only.
    void write(const T& v)
    {
        buf[back] = v;
        // publish: the reader's acquire of `mid` sees the copy above
        const int old = mid.exchange(back | kNew, std::memory_order_acq_rel);
        back = old & 3;
    }
    // Reader thread only. True if a value newer than the last read was copied into v.
    bool read(T& v)
    {
        if (!(mid.load(std::memory_order_relaxed) & kNew)) return false;
        const int old = mid.exchange(front, std::memory_order_acq_rel);
        front = old & 3;
        v = buf[front];
        return true;
    }
private:
    static constexpr int kNew = 4;
    T buf[3] {};
    int back = 0, front = 1;          // each owned by one thread
    std::atomic<int> mid { 2 };       // the middle slot, bit 2 set when the writer has put a new value there
};

} // namespace deeko
