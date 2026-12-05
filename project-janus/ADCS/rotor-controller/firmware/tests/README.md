# Host golden-master tests

These tests run the Finertia firmware on a desktop against a simulated board and motor. The reference is the C firmware (`reference/`, copies of `src/drive.c`, `src/drive.h` and `src/main.c`). Its recorded behaviour in `golden/` is what a rewrite must reproduce.

The copies are the files at commit `fc06ac3` with one later change. On 2026-12-03 the absolute speed limit `DRIVE_MAX_RPM` was raised from 3000 to 4000 rpm in `src/drive.h`, in `reference/drive.h` and in the C++ port. `spin_4000` and `spin_4000_low_bus` were added, `can_commands` and `config_validation` now probe the new limit (±4001 rpm and a 4500 rpm ceiling), and `golden/` was regenerated. The other 37 golden traces are unchanged apart from their `#` header lines. After the change the reference C and the C++ port each match all 41 traces. Figures below that say 39 scenarios (coverage, determinism, mutation and the compiler-flag checks) describe runs made before the change and were not repeated.

## Running

```sh
tests/run.sh                 # build, run every scenario against the reference, compare
tests/run.sh spin_300 boot   # selected scenarios
tests/run.sh --regen         # rewrite golden/ from the reference C
tests/run.sh --coverage      # clang source-based coverage of reference drive.c and main.c
tests/run.sh --dut cxx       # second DUT (see "Second DUT")
```

`golden/` is not kept in the repository: it is 17 MB of traces that the reference C reproduces byte for byte. Run `tests/run.sh --regen` once after cloning to write it.

The script needs `/usr/bin/clang`, CMake and Ninja. Build output goes to `$FINERTIA_TEST_BUILD`, default `$TMPDIR/finertia-host-tests`. On the machine where this was written (Apple clang 17, arm64) a clean build and run of all 39 scenarios takes about 6 s of wall time and 23 s of CPU time. The scenarios cover 106 s of simulated time.

The exit status is 0 only if every trace matches its golden trace and every run-time check passes. On a mismatch `tracecmp` prints the first differing record, the five records before it from the golden trace, and the differing field.

Layout:

| Path | Contents |
| --- | --- |
| `reference/` | copies of the C firmware sources; edited only to follow `src/` (see `reference/SOURCE.txt`) |
| `fakes/` | host Pico SDK and can2040 headers and implementation |
| `sim/` | scheduler, trace writer, board and motor model, CAN bus, run-time monitor |
| `dut/dut.h` | interface between the simulator and a firmware implementation |
| `dut/ref/` | `dut.h` for the reference C |
| `scenarios/` | scenario scripts and the `harness` entry point |
| `tools/tracecmp.c` | trace comparison |
| `golden/` | one gzip-compressed trace per scenario, written by `--regen`; not in the repository |

## Execution model

Simulated time counts cycles of a 150 MHz system clock in a 64-bit integer. Nothing reads wall time. `time_us_32()` is `offset + cycles / 150`, truncated.

Core-0 thread code (`firmware_main`), core-1 thread code (`can_core`) and the scenario script each run as a `ucontext` coroutine. Only one runs at a time. Interrupt handlers run synchronously on the stack of whatever code advanced time past their trigger, as a preempting ISR would. Each core has its own handler table, priorities, enables and PRIMASK. The PWM wrap interrupt is level-sensitive and is re-checked after `restore_interrupts`.

Firmware code costs no simulated time except where it waits on modelled hardware:

| Wait | Model |
| --- | --- |
| `sleep_us`, `busy_wait_at_least_cycles` | exact |
| SPI word | 16 bits at the SDK baud (5.000 MHz): 3.2 µs per word; `spi_is_readable` and `spi_is_busy` advance to the end of the word on the wire |
| ADC conversion | 2 µs, blocking inside `hw_set_bits(&adc_hw->cs, START_ONCE)`; sampled at the start |
| I²C | 9 bit times per byte plus start and stop at 100 kHz; 1 ms timeout when the bus is held |
| timer polling during an injected stall | 1 µs per `time_us_32` call while stalled work is pending |

ISR execution time is therefore zero. Timing margins in the traces are upper bounds; the hardware will have less (see observations).

The scheduler repeats: record an observation, advance to the earliest pending event (scenario wake-up, CAN bus event, PWM wrap, alarm, SPI word end) or 25 µs after the previous main-loop pass, whichever is first, then run core-0 main-loop iterations until one records no external effect, then let core 1 run if it has an event. `tight_loop_contents()` marks the end of an iteration. Events at the same time fire in the order scenario, CAN bus, MCU. Each scenario runs in its own process, so static storage starts zeroed as after reset.

## Trace format

One record per line. Lines starting with `#` are not compared. Times are microseconds with three decimals, truncated (`µs.ns`).

| Record | Meaning |
| --- | --- |
| `E t ctx text` | external effect of firmware code; `ctx` is `main`, `pwm`, `alarm`, `core1` or `can` (core-1 ISR) |
| `M t text` | model or scenario note (DRV8311 state changes, CAN frames on the wire, `scn:` steps) |
| `K t ...` | after every PWM interrupt that converted ADC samples (each 5 kHz control cycle) |
| `S t ...` | when drive state, fault, application fault, calibration or driver status changes |
| `H t ...` | heartbeat, 10 ms after the last observation record |
| `CHECK t PASS/FAIL text` | scenario or monitor check |
| `STAT ...` | per-scenario statistics: duty range, peak currents, sleep checks |
| `END t checks=n failures=n` | end of the scenario |

Observation fields: `st` drive state, `f` drive fault, `af` application fault, `hall` the firmware's latched Hall state, `cal` calibrated, `dst` driver status word, `duty` the last three duty counts written to the DRV8311 over SPI, `adc=raw@offset` each conversion in the interrupt with its start time in cycles after interrupt entry, `rpm` estimated speed, `tgt` target speed, `iq` measured q-axis current in A. `S` and `H` records add the plant after `|`: `sleep` (1 when nSLEEP is low), `prpm` true speed, `pth` electrical angle (rad), `pia`, `pib` phase currents (A), `piq` true q-axis current.

Effects include every GPIO configuration and write, IRQ handler, priority and enable, alarm claim and callback, PWM configuration, ADC conversions outside the PWM interrupt, I²C transactions, can2040 calls, and SPI frames. Chip-select edges on GP17 fold into one record per frame, written when the frame ends:

```
E 1669885.906 pwm spi W 19 n=4 cs=1669873.000 00c9/0000,004d/0000,0056/0000,0044/0000
```

`W 19` is a write starting at register 0x19, `cs=` the chip-select fall, then each word as MOSI/MISO.

### Comparison

`tracecmp` compares record by record and field by field. A field written `name~value` is a floating-point value and matches if `|a − b| ≤ max(1e-7, 1e-6 × max(|a|, |b|))`. Every other field, the field count and the record order must match exactly.

The float tolerance is about 8 units in the last place of a binary32 value. Firmware floats are printed with `%.9g`, which identifies a binary32 value exactly, so a rewrite that performs the same operations in the same order prints identical text. In practice any rounding difference inside the control loop changes a duty count within a few cycles, which is compared exactly; the tolerance only stops a last-digit difference in a printed float from hiding the integer record that follows it. `tracecmp` reports how many records matched only within tolerance. For the reference that count is 0.

## Second DUT

`dut/dut.h` is the whole interface between the simulator and a firmware implementation. Every function has C linkage. A C++ implementation provides:

| Function | Contract |
| --- | --- |
| `dut_name()` | short name for trace headers |
| `dut_start()` | create the core-0 coroutine (`sim_co_create`), push `SIM_CTX_MAIN`, call the firmware entry point; resume it once so start-up runs to its first idle main-loop pass |
| `dut_main_until_idle()` | resume the core-0 coroutine if it is not running |
| `dut_pwm_wrap_irq()` | call the handler the firmware installed for `PWM_IRQ_WRAP_0` (`fake_irq_handler(0, PWM_IRQ_WRAP_0)`) |
| `dut_timer_irq(alarm)` | call the alarm callback (`fake_alarm_callback(alarm)`) |
| `dut_can_irq()` | call the core-1 `PIO0_IRQ_0` handler (`fake_irq_handler(1, PIO0_IRQ_0)`) |
| `dut_core1_until_idle()` | `sim_core1_run()` |
| `dut_observe(out)` | copy state, fault, application fault, Hall state, calibration flag, driver status, speed estimate, target and measured iq, without changing firmware state or calling SDK functions |

`dut/ref/dut_ref.c` is a complete example of about 90 lines.

### The C++ port as the second DUT

`dut/cxx/` attaches the C++ port in `src/control`, `src/hw`, `src/drive` and `src/app`:

| File | What it does |
| --- | --- |
| `dut/cxx/main_cxx.cpp` | includes `src/app/main.cpp` unchanged with `main` renamed to `firmware_main` for this translation unit, and implements the state read for `dut_observe`. The objects in `main.cpp` have internal linkage, so the read has to live in this unit. The private `Drive` fields it needs (state, fault, Hall estimator, calibrated flag, driver status, target, iq) are reached through member pointers formed in explicit template instantiations, where C++ does not check access. The firmware carries no test hooks; renaming one of those fields breaks this file's build. All reads are plain or relaxed-atomic loads, with no SDK call. |
| `dut/cxx/dut_cxx.cpp` | the rest of `dut.h`, the same as `dut_ref.c`: the core-0 coroutine running `firmware_main()`, and the PWM, alarm and core-1 CAN handlers taken from the fake SDK's tables. |

`run.sh --dut cxx` with `FINERTIA_DUT_CXX_SOURCES` unset builds every `.cpp` under those four directories except `app/main.cpp`, plus the two adapter files, with `src/` as the include directory. The host build compiles them one file at a time, not as the target's unity group; with contraction off this changes no result. The C++ objects get `-fno-exceptions -fno-rtti`, as the SDK's `pico_cxx_options` applies on the target, and `-Wall -Wextra`.

```sh
tests/run.sh --dut cxx                # all 41 scenarios against the C++ port
tests/run.sh --dut cxx --coverage     # line and branch report for src/control, hw, drive, app
```

All 41 scenarios match on the C++ port, with no record matched only within float tolerance; apart from the `#` header lines the traces are byte-identical to the golden traces. `-fmath-errno` in `FIRMWARE_FLAGS` was needed for that: libc++ implements `std::sin(float)` and `std::cos(float)` with `__builtin_sinf` and `__builtin_cosf`, which `-fno-builtin` does not cover, and clang merged them into `__sincosf_stret`; `spin_3000` and `bus_sag` then differed by one duty count. With `-fmath-errno` both calls stay `sinf` and `cosf`, as in the C. The flag leaves the reference objects instruction-for-instruction unchanged. libc++ still inlines `std::fmin`, `std::fmax` and `std::fabs` as instructions where the C calls `fminf`, `fmaxf` and `fabsf`; these agree for every input except signalling NaNs, which the control path does not produce.

To run a modified copy of the port (for example a mutation), set both variables:

```sh
FINERTIA_DUT_CXX_SOURCES="/abs/copy/src/control/a.cpp;...;/abs/tests/dut/cxx/main_cxx.cpp;/abs/tests/dut/cxx/dut_cxx.cpp" \
FINERTIA_DUT_CXX_INCLUDES="/abs/copy/src" \
tests/run.sh --dut cxx
```

Leave `app/main.cpp` out of the list; `main_cxx.cpp` includes it through the include directory.

The firmware itself must:

- use the Pico SDK and can2040 calls declared in `fakes/include/`, which carry `extern "C"` guards and compile as C++20. If it needs another SDK function, add it to the fakes with an effect record. `fakes/include/pico.h` was added for the C++ port's `__not_in_flash_func`, and `fakes/include/hardware/irq.h` now includes it, as the SDK's headers include `pico.h`; neither has an external effect;
- call `tight_loop_contents()` once per main-loop iteration and wait on core 1 with `__wfe()`;
- rename its `main`, as `dut/ref/main_ref.c` does, so the harness can link its own;
- make the same SDK calls in the same order as the reference wherever the call has an external effect. The traces compare initialisation order, SPI frame contents and timing, and I²C and CAN traffic exactly. A deliberate change of order will show as a mismatch to be reviewed, not absorbed;
- be compiled with `-ffp-contract=off -fno-builtin` (the CMake file applies `FIRMWARE_FLAGS` to the second DUT). This was checked: with `-ffp-contract=fast` the reference itself differs from its golden traces in 23 of 39 scenarios (first difference a duty count off by one); without `-fno-builtin`, clang merges `sinf` and `cosf` into `__sincosf_stret` and 2 scenarios differ. These host flags make the comparison reproducible; they say nothing about the rounding of the RP2350 build, which uses its own flags.

The same path was exercised by building the reference C sources as the second DUT: all 39 scenarios matched.

## Plant model and assumptions

Assumptions the sources leave open are marked "assumed". Parameters are in `sim/board.h`.

**DRV8311P** (TI SLVSK12, October 2025).
- tSPI framing as in Table 7-9: header bit 15 R/W, bits 14–11 device ID, bits 10–3 register, bit 0 parity; data bit 15 parity. Even parity over 16 bits once `SPI_PEN` (SYS_CTRL 0x3F bit 6) is set; SYS_CTRL writes need key 0x5 in bits 14–12. Separate auto-incrementing read and write pointers. The header response carries the low byte of DEV_STS1. A parity error blocks the write and latches SPI_FLT and nFAULT; chip select rising inside a word is a frame error.
- Register reset values and masks from section 8 (FLT_MODE 0x0115, PWM_STATE 0x0777, PWM_CTRL1 7, CSA_CTRL 8). DEV_STS1 reads 0x0080 (RESET) after wake until FLT_CLR.
- Power states: off, waking (tWAKE 1 ms typical; outputs off, SPI ignored, nFAULT low), on. After nSLEEP falls the outputs keep switching for tSLEEP (100 µs); a low pulse of 10–65 µs clears faults; nFAULT is held low from 65 µs after the fall until the device is off. Registers reset on wake.
- PWM: up/down counter with the high side on while duty > counter, centred on the valley. In PWM_OSC_SYNC mode 2 the valley is the PWM_SYNC rising edge (Figure 7-11). In mode 1 PWM_SYNC_PRD reports FSYS counts per sync period after two periods (assumed). FSYS 20 MHz, adjustable by an injected error. New duties take effect at the counter peak (assumed; the data sheet does not say). PWM_STATE decodes 0 Hi-Z, 1 low side, 2 high side, 5/6 single-switch PWM, 7 complementary PWM. Switches and diodes are ideal; dead time is not modelled. OCP, UVLO and thermal protection act only when injected.

**Motor** (Faulhaber 2610T006B values from the brief). Star-connected, R = 3.485 Ω and L = 243 µH per phase, sinusoidal back-EMF with ke = (2/3)·kt per phase peak, kt = 8.0 mN·m per A of q-axis phase-peak current, 2 pole pairs, J = 7.9 g·cm², Coulomb friction 0.035 mN·m (also the breakaway torque) plus 8.85e-6 mN·m/rpm. Bus 8.4 V, an ideal source. Between output changes each phase current follows the exact exponential solution for constant terminal voltage; steps are split at every PWM edge and counter peak and limited to 1 µs while current flows (25 µs when idle). The electrical time constant is 70 µs. A phase with both switches off conducts through a body diode until its current reaches zero.

**Hall sensors.** Assumed alignment: sensor A is high for rotor flux angle θe in [30°, 210°), B and C shifted by +120° and +240°. Forward rotation then gives states 5, 1, 3, 2, 6, 4 entered at 30°, 90°, … 330°. `drive.c` accepts any order and angles through the CAN calibration, so this choice is not a firmware property; the scenarios commission these exact boundaries. Edges are ideal unless a scenario forces the lines.

**Current sense.** 0.100 Ω shunts on phases A and B with gain 50 about 1.65 V (5 V/A), output limited to 0.2–3.1 V (DESIGN.md, sense range section), ideal 12-bit ADC on 3.3 V, mid-tread, sampled at the conversion start. ADC0 is phase A, ADC1 phase B. Noise is off except in `adc_noise_1000` (Gaussian, σ = 2 mV, seed 12345, xorshift64* and Box–Muller).

**TMP100** at 0x48: pointer and configuration registers, 9- to 12-bit left-justified two's complement result of the set temperature (no conversion delay), modes for NACK, NACK on reads only, and bus held.

**CAN** at 500 kbit/s between the controller and one external node. Frames are serialised with CRC-15 and bit stuffing to get their exact length; arbitration by identifier; 3-bit intermission; the external node always acknowledges. The fake can2040 keeps a 4-entry transmit queue and calls the firmware callback only from `can2040_pio_irq_handler`, with `NOTIFY_RX` for received frames, `NOTIFY_TX` for its own and `NOTIFY_ERROR` only when a scenario injects a PIO FIFO overrun. Delivery happens at the end of EOF (assumed).

## Scenarios

| Scenario | What it does |
| --- | --- |
| `boot` | power-up, TMP100 configuration, CAN start, status, telemetry and phase-sample replies while disarmed |
| `spin_300`, `spin_1000`, `spin_3000` | commission over CAN, arm, run from rest to the speed, stop with a zero command |
| `spin_4000`, `spin_4000_low_bus` | the same to the 4000 rpm absolute limit with a 4000 rpm calibrated ceiling, on an 8.4 V and a 6.0 V bus |
| `spin_reverse_1000` | the same to −1000 rpm |
| `speed_change` | lower target to 800 rpm during the ramp to 1000 (accepted), then increase to 1200 rpm |
| `decel_command` | 500 rpm commanded at 1000 rpm: coast, reply STATE |
| `reverse_command` | −300 rpm commanded at +300 rpm: coast; re-arm and run reversed |
| `stop_and_rearm` | disarm while running, wait for rest, re-arm and run |
| `lease_running` | speed commands stop while running: application lease fault, cleared by DISARM |
| `lease_armed` | no speed command after ARM: application lease fault |
| `lease_drive_fault` | last command timed so its lease ends inside a TMP100 read: the drive lease fault is latched, then erased by main |
| `stall_blocked` | blocked rotor at 300 rpm: Hall (stall) fault 1.5 s after start |
| `overcurrent` | sense offset step to 0.15 A while running: current fault |
| `overcurrent_threshold` | blocked rotor; sampled current 0.1225 A does not trip, 0.1275 A does |
| `adc_faults` | while running: each ADC result stuck high and low on each channel, each conversion never completing, error flag |
| `adc_zero_faults` | at ARM: zero outside 1800–2300 on each side of each channel, conversion timeouts, error flag |
| `overspeed` | ceiling 1000 rpm; external torque drives the rotor past 1100 rpm |
| `driven_backwards` | external torque turns the rotor against a +300 rpm command: Hall fault |
| `hall_faults` | illegal state 0 while armed, 7 while running, two-sector jump while running |
| `driver_fault_pin` | DRV8311 OCP with nFAULT while running; OT status bits without nFAULT found by the periodic status read |
| `temperature_trip` | 65 °C trip while running, DISARM refused at 60 °C, accepted at 59.5 °C |
| `tmp100_faults` | NACK at boot, negative temperature, NACK while running, NACK on reads, bus held, readings of 126 °C and −41 °C |
| `arm_spi_failures` | each read, write and check in `configure_driver` and the final status read failing in turn |
| `start_spi_failures` | each step of the start sequence in `drive_set_speed_rpm` failing in turn, including nFAULT after PWM_STATE |
| `running_spi_failures` | duty write timeout, duty readback parity and mismatch, status read parity while running |
| `timing_faults` | PWM interrupt latency of 150 and 151 cycles; PWM interrupt blocked for 3 ms |
| `arm_rejections` | ARM before 250 ms of Hall quiet, with an illegal state, with a Hall edge or illegal state during wake, while faulted, twice; speed command after a Hall edge |
| `can_commands` | every CONTROL.md command with valid, malformed and out-of-range payloads, ignored frames (other ID, extended, RTR, DLC 0, 9, 15) |
| `config_validation` | commit refused for each reachable calibration limit and Hall-table error |
| `can_rx_overflow` | 40 commands during ARM overflow the receive ring; injected PIO overrun while running |
| `can_tx_backlog` | 30 back-to-back commands while running starve the replies: reply ring overflow |
| `init_clock`, `init_clock_divider`, `init_no_alarm` | `drive_init` fails on a 150.5 MHz clock, a 3 GHz clock (wrap above 65536), no free alarm |
| `hall_glitch` | two Hall edges 50 µs apart: telemetry speed clamps at ±32767; the same while running trips overspeed |
| `bus_sag` | bus ramps from 8.4 V to 3.0 V at 2400 rpm and back: current-loop voltage saturation |
| `timer_wrap` | `time_us_32` wraps during a 300 rpm run |
| `adc_noise_1000` | 1000 rpm with ADC noise |

Gains in every scenario are the starting values from the brief, unchanged: current Kp 0.0454 /A and Ki 652 /(A·s) in fraction-of-bus units (Ki/Kp = 14361 s⁻¹ cancels the winding pole R/L = 14342 s⁻¹), speed Kp 2.60e-4 A/rpm and Ki 1.63e-3 A/(rpm·s), current limit 0.100 A, ceiling 3000 rpm except where noted. They were stable at every speed tested.

Checks applied to every scenario by `sim/monitor.c`: nSLEEP is low whenever the drive leaves ARMED_IDLE or RUNNING, the bridge outputs are off 300 µs later, and every duty count written while running is within 27 %–99.5 % of the DRV8311 half period (half a count of tolerance).

## Coverage

`run.sh --coverage`, all 39 scenarios:

| File | Lines | Branches |
| --- | --- | --- |
| `drive.c` | 586 of 600, 97.7 % | 345 of 380, 90.8 % |
| `main.c` | 361 of 364, 99.2 % | 202 of 208, 97.1 % |

Every function is executed. Uncovered lines, none reachable through `main.c` with the hardware modelled:

| Lines | Code | Why not reached |
| --- | --- | --- |
| drive.c:533 | `drive_init` already initialised | `main` calls it once |
| drive.c:598 | `drive_service` before init | `main` calls it only when `drive_ready` |
| drive.c:602 | 5 s ARMED_IDLE timeout | `main.c:519` trips the 250 ms command lease first; an accepted speed command leaves ARMED_IDLE |
| drive.c:610 | `drive_set_calibration` guard | `configure()` checks the state first and always passes a valid pointer |
| drive.c:647 | Hall angles not summing to 2π | widths are wrapped differences, so their sum is a multiple of 2π; with each width in 0.5–1.7 rad only 2π is possible |
| drive.c:682 | `drive_arm` before init | every caller in `main.c` requires `drive_ready` |
| drive.c:743 | speed before init or not finite | `main` passes a converted `int16` and only when armed |
| main.c:257 | non-finite telemetry value | speed, target and current are always finite |
| main.c:465 | command older than the lease when dequeued | needs the main loop blocked for 250 ms; the longest block is ARM, about 4.7 ms |

Uncovered branches are the same guards plus: the CAN parameter checks that duplicate `drive_set_calibration` (`main.c:357` rejects zero, negative and non-finite values first, so `drive.c:612–622` non-finite and lower-bound terms and `drive.c:634`, `636` state 0, 7 and angle range never fire); interrupt races between a drive fault and `main`'s 1 ms status poll (`drive.c:749`, `755`, `792`); `spi_is_busy` after the last word (`drive.c:150`) and zero Hall intervals (`drive.c:285`), which the SPI and timer models do not produce; `direction == 0` with a non-zero interval (`drive.c:301`), which the code never sets; and a phase sample requested while running with `cycle_count == 0` or an age of 65535 µs or more (`main.c:296`).

## Verification done

- Determinism: two complete runs gave byte-identical traces for all 39 scenarios, and the golden files decompress to byte-identical copies of a fresh run. Builds at `-O0` and with coverage instrumentation give identical traces.
- Physical sanity, from the traces: the rotor reached 299.6, 999.4, 3000.2 and −999.6 rpm against 300, 1000, 3000 and −1000 rpm commands, with the firmware estimate within 0.3 % of the true speed. The largest true phase current while running was 62 mA at 3000 rpm and 100.8 mA with the rotor blocked at the 100 mA limit, against the 125 mA trip level; the largest measured |iq| was 100.5 mA outside the scenario that injects a sense offset. Duty counts stayed between 27.2 % and 99.6 % of the half period. All 121 sleep checks passed. All 1325 checks passed.
- Mutation: one-constant changes in a scratch copy of `reference/drive.c`, run against these golden traces:

| Mutation | Result |
| --- | --- |
| `stall_us` 1500000 → 1400000 | `stall_blocked` fails |
| `speed_ramp_rpm_s` 300 → 301 | 30 scenarios fail |
| current trip factor 1.20 → 1.25 | passed at first; `overcurrent_threshold` was added and now fails |
| current trip factor 1.20 → 1.15 | `overcurrent_threshold` fails |
| `maximum_control_gap_us` 1000 → 1100 | passes (not detected) |

The control-gap mutation survives because the alarm runs every 2 ms and the duty writes, which refresh `control_time_us`, sit at a fixed phase relative to it. With the calibration timing these scenarios use, the gap seen by the alarm is 1115 µs, which trips at either threshold. Pinning the threshold would need a scenario that shifts the control-cycle phase.

Not verified here: anything about real hardware timing, the on-target build flags, the DRV8311 duty-load instant, the INA241 transient response, can2040's bit-level behaviour, and any C++ implementation.

## Observations on the reference firmware

These are what the traces show the C does. CONTROL.md and the source disagree in places; the tests follow the source.

1. **A main-loop trip erases a latched drive fault.** `trip()` (main.c:60) calls `drive_arm(false)`, which calls `coast(DRIVE_FAULT_NONE)` (drive.c:684–687) and replaces any drive fault the PWM interrupt latched before `main` noticed it. `lease_drive_fault` shows the drive lease fault (`st=3 f=8`) at 1500.273 ms replaced 207 µs later by `st=0 f=0 af=5`. The same applies to any drive fault in the up to 1 ms before `main`'s status poll (main.c:511) if a temperature, CAN or lease trip happens in that window.
2. **The drive's own command lease is reachable only while `main` is blocked.** `main.c:519` trips at ≥ 250 ms from reception, `drive.c:459` at > 250 ms from processing, so `main` acts first unless it is inside an I²C transaction or ARM as the lease ends (`lease_drive_fault`).
3. **The 5 s ARMED_IDLE timeout (drive.c:601) is unreachable** for the same reason.
4. **A lower speed command coasts.** At 1000 rpm, a 500 rpm command coasts and is rejected with STATE (drive.c:762–768, `decel_command`). CONTROL.md describes this only for direction changes.
5. **A Hall glitch reads as overspeed.** The speed estimate accepts any non-zero edge interval (drive.c:285). Two forward edges 50 µs apart give about 10⁵ rpm, which trips OVERSPEED while running and saturates the telemetry speed while disarmed (`hall_glitch`). DESIGN.md lists optional 1 nF filters on the Hall lines for extra edges.
6. **A DRV8311 fault present at wake is reported as an SPI fault.** `configure_driver` rejects any DEV_STS1 bit other than RESET (drive.c:219), and `drive_arm` maps that to DRIVE_FAULT_SPI (drive.c:712–714) (`arm_spi_failures`, "status shows OT at wake").
7. **nFAULT after the PWM_STATE readback** puts nSLEEP low but leaves the state ARMED_IDLE (drive.c:792–795); `main` replies RANGE because it is still armed (main.c:433–434), and the next PWM interrupt records the driver fault (`start_spi_failures`).
8. **The ADC range check cannot trip on current.** With the 0.2–3.1 V amplifier swing in DESIGN.md the codes stay within 248–3848, inside the 220–3875 window of drive.c:366; only a converter or wiring fault reaches it.
9. **Integral gains cannot be set to zero over CAN.** `drive_set_calibration` allows Ki = 0 (drive.c:614, 618) but `main.c:357` rejects values ≤ 0.
10. **The 99.5 % duty clamp rounds up to 249 of 250 counts, 99.6 %** (drive.c:359–361, seen in `bus_sag`).
11. **Arming needs 250 ms after a commit**, because `drive_set_calibration` restarts the Hall quiet time (drive.c:655, `arm_rejections`). CONTROL.md does not mention it.
12. **Sampling window.** With zero ISR execution time the second conversion ends exactly at the 5 µs limit when interrupt entry is 1.000 µs late (`timing_faults`), so the entry check at drive.c:333 (≤ 1 µs) admits latencies that the check at drive.c:341 then rejects. On hardware, entry latency and the code before the first conversion share that 1 µs.
13. **Duty update margin.** The duty frame starts at the PWM interrupt and ends 10.9 µs after the sync edge, 1.6 µs before the counter peak at which this model loads duties. Interrupt latency and code time on the RP2350 reduce that margin; if the DRV8311 loads at the peak, a late frame is applied a half or whole period later. Measure on hardware.
14. **A step in bus voltage trips the current check.** With the bus stepped from 8.4 V to 3.0 V at 2400 rpm, the first control cycle samples 0.22 A and coasts. This is a plant result, not a defect: the duty set for 8.4 V suddenly applies a different voltage. `bus_sag` uses 540 ms ramps instead; on 3.0 V the drive saturated and held 2282 rpm.
