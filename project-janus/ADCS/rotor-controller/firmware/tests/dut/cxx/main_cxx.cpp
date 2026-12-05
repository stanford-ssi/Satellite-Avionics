// Compiles the C++ port's composition root (src/app/main.cpp) unchanged, with
// main renamed for this translation unit only (as dut/ref/main_ref.c does for
// the C), and reads the observable state for dut_observe().
//
// The objects in main.cpp have internal linkage, so they are reachable only
// from this translation unit. The drive fields the trace needs are private
// members of finertia::Drive. They are read through member pointers formed in
// explicit template instantiations, where C++ does not apply access checks
// ([temp.spec.general]/6 in C++20). This keeps the firmware free of test hooks;
// if a field is renamed or removed, this file stops compiling.
#define main firmware_main
#include "app/main.cpp"
#undef main

#include "../dut.h"

// Expose<&Drive::member, Tag> defines member_of(Tag) returning the member
// pointer. Tag only selects the overload. These are at namespace scope (not
// in an unnamed namespace) because an explicit instantiation must appear in
// the namespace of its template.
template <auto Member, typename Tag>
struct Expose {
    friend constexpr auto member_of(Tag) { return Member; }
};

struct StateTag { friend constexpr auto member_of(StateTag); };
struct FaultTag { friend constexpr auto member_of(FaultTag); };
struct HallTag { friend constexpr auto member_of(HallTag); };
struct CalibratedTag { friend constexpr auto member_of(CalibratedTag); };
struct DriverStatusTag { friend constexpr auto member_of(DriverStatusTag); };
struct TargetTag { friend constexpr auto member_of(TargetTag); };
struct IqTag { friend constexpr auto member_of(IqTag); };

template struct Expose<&finertia::Drive::state_, StateTag>;
template struct Expose<&finertia::Drive::fault_, FaultTag>;
template struct Expose<&finertia::Drive::hall_, HallTag>;
template struct Expose<&finertia::Drive::calibrated_, CalibratedTag>;
template struct Expose<&finertia::Drive::driver_status_, DriverStatusTag>;
template struct Expose<&finertia::Drive::target_rpm_, TargetTag>;
template struct Expose<&finertia::Drive::iq_a_, IqTag>;

// Plain loads only: no SDK call, no InterruptGuard, no state change. The
// relaxed atomic loads are ordinary loads on the host, like the C adapter's
// reads of the volatile live struct.
void cxx_observe(dut_obs_t *out)
{
    const finertia::Drive &d = drive;
    const finertia::HallEstimator &hall = d.*member_of(HallTag{});
    out->drive_state = static_cast<int>((d.*member_of(StateTag{})).load(std::memory_order_relaxed));
    out->drive_fault = static_cast<int>((d.*member_of(FaultTag{})).load(std::memory_order_relaxed));
    out->app_fault = static_cast<int>(app.app_fault());
    out->hall_state = hall.state();
    out->calibrated = (d.*member_of(CalibratedTag{})) ? 1 : 0;
    out->driver_status = d.*member_of(DriverStatusTag{});
    out->speed_rpm = hall.speed_rpm();
    out->target_rpm = (d.*member_of(TargetTag{})).load(std::memory_order_relaxed);
    out->iq_a = (d.*member_of(IqTag{})).load(std::memory_order_relaxed);
}
