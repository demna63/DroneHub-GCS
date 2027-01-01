#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

/// Ends the program when the last step of its end hangs (#312).
///
/// With a network but without internet a question to the DNS takes many seconds, and nobody can break it off: getaddrinfo() knows no
/// way, and to abort the request of a map tile does not end its question. ~QCoreApplication waits for all of them. Until then the
/// app is a window that is gone and a process that is not, and a user who kills it is right.
///
/// Made before the application, so it goes after it. start() is called when everything is saved and shut down. What is not done then
/// in time is only the destructor of the application: nothing is lost with it.
class ExitGuard
{
public:
    explicit ExitGuard(std::chrono::milliseconds most = std::chrono::seconds(3)) : _most(most) {}
    ~ExitGuard()
    {
        {
            const std::lock_guard lock(_mutex);
            _ended = true;
        }
        _wakes.notify_all();
        if (_thread.joinable()) {
            _thread.join();
        }
    }
    ExitGuard(const ExitGuard &) = delete;
    ExitGuard &operator=(const ExitGuard &) = delete;

    /// Once
    void start(int exitCode)
    {
        _thread = std::thread([this, exitCode]() {
            std::unique_lock lock(_mutex);
            if (!_wakes.wait_for(lock, _most, [this]() { return _ended; })) {
                (void) std::fputs("DroneHub: the end of the application hangs, most likely in a question to the DNS. It is cut off\n", stderr);
                (void) std::fflush(nullptr);
                std::_Exit(exitCode);
            }
        });
    }

private:
    const std::chrono::milliseconds _most;
    std::mutex _mutex;
    std::condition_variable _wakes;
    bool _ended = false;
    std::thread _thread;
};
