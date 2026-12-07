# Boot countdown that never counts down

A draft patch for the 2.11BSD second-stage boot program (`/boot`, built
from `/usr/src/sys/pdpstand`). It has been built but **never booted**.

## The problem

On an automatic boot the boot program prints

```
Press <CR> to boot, or any other key to abort:  5
```

and counts down to 0. On a PDP-11/73 with a Mentec processor board it
stays at 5 until a key is pressed.

The countdown is `getchar2()` in `prf.c` (version 1.5, 2020/3/20). The
boot program runs without interrupts, so it times the wait by polling the
line clock's status register, LKS at 177546: it writes 0 to it and counts
each time bit 7, the clock monitor bit, goes from 0 to 1. Fifty of those
make one count.

If bit 7 never changes, the wait never ends. That happens when the
processor keeps only the interrupt enable in LKS, or when the line clock
is switched off at the front panel. The kernel is not affected in the
first case, because it takes the clock as an interrupt; that is why the
same machine keeps time once it is up.

According to simh's processor table (`HAS_LTCM` in `pdp11_defs.h`) every
DEC processor that can run 2.11BSD has the monitor bit: the 11/44, 11/70
and all the J-11 boards. So this should only be seen on other makers'
boards, or with the clock switched off.

## The change

`prf.c.diff` changes `getchar2()` only:

* Until a tick has actually been seen, each wait is also limited to
  `NOTICK` (30,000) passes through the polling loop, so the countdown
  finishes on a machine with no usable monitor bit.
* A machine whose bit is already set on entry and clears when written is
  trusted at once, and is timed by clock ticks exactly as before. That
  covers every machine on which the countdown works today, simh included,
  so nothing changes for them.
* A bit that is stuck on is handled like one that is missing.

The fallback is a count of loop passes, not a time. By instruction count
it should be somewhere under a second per digit on an 11/73; it has not
been timed. `NOTICK` must stay below 32768.

## What has been checked

* The diff applies with 2.11BSD's own `patch` (`patch prf.c < prf.c.diff`).
* A full `make boot` in a scratch copy of pdpstand, before and after the
  patch. The unpatched build, stripped, is byte for byte the `/boot`
  that is installed (23,642 bytes), so the build is the same one that
  made the boot program in use. The patched one is 23,706 bytes: 62
  bytes more text and 2 more data.
* The optimized assembly for `getchar2` was read through. It uses only
  equal/not-equal branches, so the `-O` bug with unsigned branches does
  not touch it.

Not checked: it has not been run on any machine, with or without the
monitor bit. The Mentec board's register was not examined directly; that
it lacks the bit is inferred from the countdown standing still while the
kernel's clock works.

## Trying it

```
cd /usr/src/sys/pdpstand
cp prf.c prf.c.orig
patch prf.c < prf.c.diff
make boot
```

Do not replace `/boot` to try it. Put the new one beside it, stripped as
`make install` would leave it:

```
cp boot /boot.new
strip /boot.new
```

The boot program can load another copy of itself like any other
standalone program, and it hands on its boot flags. So:

1. Reboot. At the countdown press a key other than Return, to get the
   `:` prompt.
2. Type the device from the "Boot from" line, the new name, and the
   number 0, for example

   ```
   : ra(0,0,0)boot.new 0
   ```

   The 0 clears the flags. Without it the new copy is told to ask for a
   name and skips its own countdown.
3. The new copy prints its own "Boot from" line and countdown. It should
   count 5 4 3 2 1 0 and then boot `unix` multi-user.

If it misbehaves, restart the machine: `/boot` is untouched. Loading one
boot program from another has not been tried here; the registers it
passes are the ones it expects on entry (`M.s`).

Once it is known to work:

```
cp /boot /boot.old
install -s -m 744 boot /
```

`make install` does the same but also reinstalls `toyset` and
`disklabel`. To go back, copy `/boot.old` over `/boot`. Keep another way
to boot the machine at hand while doing this: the boot block loads
`/boot` by name and offers no choice before it.
