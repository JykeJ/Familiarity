#pragma once
#include <chrono>
#include <cstdint>

namespace fam::metrics
{
    using Clock = std::chrono::steady_clock;

    void SetEnabled(bool a_enabled);
    bool Enabled();

    Clock::time_point Now();
    double Ms(Clock::time_point a_start);

    void Log(const char* a_name, double a_ms, const char* a_extra = nullptr);

    // Aggregate for the hottest call (store::Project).
    void Project(double a_ms);
    void FlushProject();

    class Scope
    {
    public:
        explicit Scope(const char* a_name, double a_minMs = 0.0);
        ~Scope();
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
    private:
        const char*       name{ nullptr };
        Clock::time_point start{};
        double            minMs{ 0.0 };
        bool              active{ false };
    };
}
