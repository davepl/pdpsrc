# Whetstone Benchmark - 2.11BSD Edition

The floating-point companion to the Dhrystone benchmark in [`../dry`](../dry):
`dry29` measures integer performance, `whetstone` measures floating point, and
both report the same way: K&R C, `times()` user time at HZ=60, an automatic
retry with ten times the loops until a run takes at least 5 seconds, and a
plain integer report.

It is the classic Whetstone of Curnow and Wichmann (1976), from Rich Painter's
C translation, in double precision: array and procedure arithmetic, conditional
jumps, integer arithmetic, and the trigonometric and standard functions
(`sin`, `cos`, `atan`, `sqrt`, `exp`, `log`).

## Building and running

```sh
make            # cc -O -o whetstone whetstone.c -lm
./whetstone     # starts at 1 loop and scales up
./whetstone 50  # start at 50 loops
```

The same source builds on macOS and Linux for comparison.

## Output

```
Whetstone Benchmark, Version C, Double Precision (2.11BSD Edition)
Using times(), HZ=60; one loop = 10,000 Whetstone instructions

Final values of a one-loop run (self-check):

Module 2  E1[1]     -0.068342   should be:    -0.068342
...
Module 11 X          0.834666   should be:     0.834666

Trying 1 loops through Whetstone:
Measured time too small to obtain meaningful results

Trying 10 loops through Whetstone:
User time for 10 loops (100 thousand Whetstones): 9.11 seconds
Thousand Whetstones per second (KWIPS):             11.0
Million Whetstones per second (MWIPS):           0.011
Self-check:                                       PASS
```

(An 11/73 under 2.11BSD; the timing is approximate.)

- **One loop** is 10,000 Whetstone instructions, a tenth of the classic
  program's loop, so a slow PDP-11 finishes in seconds: it starts at one loop
  and multiplies by ten until a run takes 5 seconds. The rate is the same
  whatever the loop size.
- **KWIPS** is thousands of Whetstone instructions per second of user time,
  to a tenth;
  **MWIPS** is the same in millions, the figure usually quoted.
- **Self-check**: before timing, one untimed loop runs and every module's
  final values are compared with reference values (to 0.00001, which leaves
  room for the PDP-11's 56-bit double and its math library). A mismatch is
  marked `MISMATCH`, the report says `FAIL`, and the exit status is 1. The
  check runs at a fixed loop count because the values of the decaying modules
  depend on how many loops ran.

The check lines go to stderr, so `./whetstone 2>/dev/null` prints only the
result.

## Notes for the PDP-11

- Floating point needs an FPU (FP11, FPF11, or the J11's FPJ11) to give
  meaningful numbers. Without one, 2.11BSD emulates floating point in the
  kernel and this measures that emulation.
- `100 * HZ * loops` is computed in a 32-bit `long`, which covers up to about
  350,000 loops - far beyond what a PDP-11 needs.
- The untimed self-check costs one loop, about a second on an 11/73.
