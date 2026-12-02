/*
 ****************************************************************************
 *
 *                   "WHETSTONE" Benchmark Program
 *                   -----------------------------
 *
 * Version:      C, Double Precision (2.11BSD Edition)
 * File:         whetstone.c
 * Authors:      H. J. Curnow and B. A. Wichmann, "A Synthetic Benchmark",
 *               The Computer Journal 19(1), 1976 (the Algol original).
 *               Rich Painter, C translation (Painter Engineering).
 *               Dave Plummer, 2.11BSD edition, companion to dry29.
 *
 * Description:  The floating-point companion to the Dhrystone benchmark in
 *               ../dry: the classic Whetstone modules (array and procedure
 *               arithmetic, conditional jumps, integer arithmetic, the trig
 *               and standard functions) in double precision. One loop is
 *               10,000 Whetstone instructions (a tenth of the classic loop,
 *               so a slow PDP-11 is timed in seconds, not minutes); the result
 *               is reported in KWIPS and MWIPS (thousand / million Whetstone
 *               instructions per second of user CPU time). An untimed one-loop
 *               run first checks every module's final values against
 *               reference values.
 *
 *               A PDP-11 needs an FPU (FP11, FPF11, or the J11's) for useful
 *               numbers; without one, 2.11BSD emulates floating point in the
 *               kernel and this measures that emulation.
 *
 * Compilation:  cc -O -o whetstone whetstone.c -lm
 *
 * Usage:        ./whetstone [loops]
 *
 ****************************************************************************
 */

#define Version "C, Double Precision (2.11BSD Edition)"

#include <stdio.h>
#include <math.h>
#include <sys/types.h>
#include <sys/times.h>
#ifndef BSD29
#include <stdlib.h>     /* atol, exit */
#endif

/* 2.11BSD PDP-11 configuration, as in dry29. */
#define HZ 60           /* times() ticks per second */
#define CLOCK_TYPE "times()"
#define Too_Small_Time (5 * HZ)     /* require at least 5 seconds */
#define LOOPS 1         /* default; one loop = 10,000 Whetstone instructions */

/* Per-loop module counts of the classic program (module 5 and module 10
   are empty in it, and module 1 is run zero times). */
#define N1 0L
#define N2 12L
#define N3 14L
#define N4 345L
#define N6 210L
#define N7 32L
#define N8 899L
#define N9 616L
#define N10 0L
#define N11 93L
#define SCALE 10L       /* the counts above are per 1/100 classic (100,000
                           instruction) loop, so ten of them make one loop */

/* Reference values of a one-loop run, IEEE double on a modern host; checked
   to within CHECK_TOLERANCE, which leaves room for the PDP-11's 56-bit double
   and its own math library. */
#define CHECK_TOLERANCE 0.00001
#define REF2_1 -0.06834220
#define REF2_2 -0.46263766
#define REF2_3 -0.72971839
#define REF2_4 -1.12397907
#define REF3_1 -0.05533645
#define REF3_2 -0.44743656
#define REF3_3 -0.71097339
#define REF3_4 -1.10309806
#define REF7_X 0.49040732
#define REF7_Y 0.49039249
#define REF8_Z 0.99993750
#define REF11_X 0.83466552

double T, T1, T2;
double E1[5];
int J, K, L;

/* Check values: what each module leaves behind, recorded for reporting. */
double X1, X2, X3, X4, X, Y, Z;
double M2[5], M3[5], M7X, M7Y, M8Z, M11X;
int M4J, M6J, M6K, M6L;
double M6E[5], M9E[5];
int Failures;

void whetstone();
void PA();
void P0();
void P3();
void check();

int main(argc, argv)
int argc;
char *argv[];
{
    long loops;
    long Begin_Time, End_Time, User_Time, kwips10, mwips1000;
    struct tms time_buffer;
    int done;

    if (argc > 2) {
        printf("Usage: %s [loops]\n", argv[0]);
        exit(1);
    }
    loops = argc == 2 ? atol(argv[1]) : LOOPS;
    if (loops <= 0)
        loops = LOOPS;

    printf("\n");
    printf("Whetstone Benchmark, Version %s\n", Version);
    printf("Using %s, HZ=%ld; one loop = 10,000 Whetstone instructions\n",
        CLOCK_TYPE, (long)HZ);
    printf("\n");

    /* Untimed self-check: one loop, against reference values. The values
       depend on the loop count, so they are checked at this fixed count. */
    fflush(stdout);
    whetstone(1L);
    fprintf(stderr, "Final values of a one-loop run (self-check):\n\n");
    check("Module 2  E1[1]", M2[1], REF2_1);
    check("          E1[2]", M2[2], REF2_2);
    check("          E1[3]", M2[3], REF2_3);
    check("          E1[4]", M2[4], REF2_4);
    check("Module 3  E1[1]", M3[1], REF3_1);
    check("          E1[2]", M3[2], REF3_2);
    check("          E1[3]", M3[3], REF3_3);
    check("          E1[4]", M3[4], REF3_4);
    check("Module 4  J", (double)M4J, 1.0);
    check("Module 6  J", (double)M6J, 1.0);
    check("          K", (double)M6K, 2.0);
    check("          L", (double)M6L, 3.0);
    check("          E1[1]", M6E[1], 6.0);
    check("          E1[2]", M6E[2], 6.0);
    check("Module 7  X", M7X, REF7_X);
    check("          Y", M7Y, REF7_Y);
    check("Module 8  Z", M8Z, REF8_Z);
    check("Module 9  E1[1]", M9E[1], 3.0);
    check("          E1[2]", M9E[2], 2.0);
    check("          E1[3]", M9E[3], 3.0);
    check("Module 11 X", M11X, REF11_X);
    fprintf(stderr, "\n");

    done = 0;
    while (!done) {
        printf("Trying %ld loops through Whetstone:\n", loops);
        times(&time_buffer);
        Begin_Time = (long)time_buffer.tms_utime;
        whetstone(loops);
        times(&time_buffer);
        End_Time = (long)time_buffer.tms_utime;
        User_Time = End_Time - Begin_Time;

        if (User_Time < Too_Small_Time) {
            printf("Measured time too small to obtain meaningful results\n\n");
            loops = loops * 10L;
        } else
            done = 1;
    }

    /* KWIPS = 10 * loops / seconds, kept in tenths, in integer arithmetic
       like dry29. 100 * HZ * loops fits a 32-bit long up to about 350,000
       loops, far more than a PDP-11 needs. */
    kwips10 = (100L * HZ * loops + User_Time / 2L) / User_Time;
    mwips1000 = (kwips10 + 5L) / 10L;
    printf("User time for %ld loops (%ld thousand Whetstones): %ld.%02ld seconds\n",
        loops, loops * 10L, User_Time / HZ, (User_Time % HZ) * 100L / HZ);
    printf("Thousand Whetstones per second (KWIPS):     %8ld.%01ld\n",
        kwips10 / 10L, kwips10 % 10L);
    printf("Million Whetstones per second (MWIPS):      %6ld.%03ld\n",
        mwips1000 / 1000L, mwips1000 % 1000L);
    printf("Self-check:                                 %10s\n", Failures ? "FAIL" : "PASS");
    printf("\n");
    return Failures ? 1 : 0;
}

/* One timed or checking run: every module, scaled by loops. The final values
   of each module are kept for the self-check. */
void whetstone(loops)
long loops;
{
    long I, n2, n3, n4, n6, n7, n8, n9, n11;

    n2 = N2 * SCALE * loops; n3 = N3 * SCALE * loops;
    n4 = N4 * SCALE * loops; n6 = N6 * SCALE * loops;
    n7 = N7 * SCALE * loops; n8 = N8 * SCALE * loops;
    n9 = N9 * SCALE * loops; n11 = N11 * SCALE * loops;


    T = 0.499975;
    T1 = 0.50025;
    T2 = 2.0;

    /* Module 1: simple identifiers (run zero times, as in the original). */
    X1 = 1.0; X2 = -1.0; X3 = -1.0; X4 = -1.0;
    for (I = 1; I <= N1; I++) {
        X1 = (X1 + X2 + X3 - X4) * T;
        X2 = (X1 + X2 - X3 + X4) * T;
        X3 = (X1 - X2 + X3 + X4) * T;
        X4 = (-X1 + X2 + X3 + X4) * T;
    }

    /* Module 2: array elements. */
    E1[1] = 1.0; E1[2] = -1.0; E1[3] = -1.0; E1[4] = -1.0;
    for (I = 1; I <= n2; I++) {
        E1[1] = (E1[1] + E1[2] + E1[3] - E1[4]) * T;
        E1[2] = (E1[1] + E1[2] - E1[3] + E1[4]) * T;
        E1[3] = (E1[1] - E1[2] + E1[3] + E1[4]) * T;
        E1[4] = (-E1[1] + E1[2] + E1[3] + E1[4]) * T;
    }
    for (I = 1; I <= 4; I++) M2[I] = E1[I];

    /* Module 3: array as a parameter. */
    for (I = 1; I <= n3; I++)
        PA(E1);
    for (I = 1; I <= 4; I++) M3[I] = E1[I];

    /* Module 4: conditional jumps. */
    J = 1;
    for (I = 1; I <= n4; I++) {
        if (J == 1) J = 2; else J = 3;
        if (J > 2) J = 0; else J = 1;
        if (J < 1) J = 1; else J = 0;
    }
    M4J = J;

    /* Module 6: integer arithmetic. */
    J = 1; K = 2; L = 3;
    for (I = 1; I <= n6; I++) {
        J = J * (K - J) * (L - K);
        K = L * K - (L - J) * K;
        L = (L - K) * (K + J);
        E1[L - 1] = J + K + L;
        E1[K - 1] = J * K * L;
    }
    M6J = J; M6K = K; M6L = L;
    for (I = 1; I <= 4; I++) M6E[I] = E1[I];

    /* Module 7: trigonometric functions. */
    X = 0.5; Y = 0.5;
    for (I = 1; I <= n7; I++) {
        X = T * atan(T2 * sin(X) * cos(X) / (cos(X + Y) + cos(X - Y) - 1.0));
        Y = T * atan(T2 * sin(Y) * cos(Y) / (cos(X + Y) + cos(X - Y) - 1.0));
    }
    M7X = X; M7Y = Y;

    /* Module 8: procedure calls. */
    X = 1.0; Y = 1.0; Z = 1.0;
    for (I = 1; I <= n8; I++)
        P3(X, Y, &Z);
    M8Z = Z;

    /* Module 9: array references. */
    J = 1; K = 2; L = 3;
    E1[1] = 1.0; E1[2] = 2.0; E1[3] = 3.0;
    for (I = 1; I <= n9; I++)
        P0();
    for (I = 1; I <= 4; I++) M9E[I] = E1[I];

    /* Module 10: integer arithmetic (run zero times, as in the original). */
    J = 2; K = 3;
    for (I = 1; I <= N10; I++) {
        J = J + K; K = J + K; J = K - J; K = K - J - J;
    }

    /* Module 11: standard functions. */
    X = 0.75;
    for (I = 1; I <= n11; I++)
        X = sqrt(exp(log(X) / T1));
    M11X = X;
}

/* Module 3's procedure: repeated operations on an array passed by reference. */
void PA(E)
double E[];
{
    int j;
    for (j = 0; j < 6; j++) {
        E[1] = (E[1] + E[2] + E[3] - E[4]) * T;
        E[2] = (E[1] + E[2] - E[3] + E[4]) * T;
        E[3] = (E[1] - E[2] + E[3] + E[4]) * T;
        E[4] = (-E[1] + E[2] + E[3] + E[4]) / T2;
    }
}

/* Module 9's procedure: array references through global indices. */
void P0()
{
    E1[J] = E1[K];
    E1[K] = E1[L];
    E1[L] = E1[J];
}

/* Module 8's procedure: arithmetic on value parameters, result by address. */
void P3(x, y, z)
double x, y, *z;
{
    double x1, y1;
    x1 = x; y1 = y;
    x1 = T * (x1 + y1);
    y1 = T * (x1 + y1);
    *z = (x1 + y1) / T2;
}

/* Print one check value and compare it with the reference to six places. */
void check(name, value, expect)
char *name;
double value, expect;
{
    double diff;
    diff = value - expect;
    if (diff < 0.0)
        diff = -diff;
    fprintf(stderr, "%-16s %12.6f   should be: %12.6f%s\n", name, value, expect,
        diff > CHECK_TOLERANCE ? "   MISMATCH" : "");
    if (diff > CHECK_TOLERANCE)
        Failures++;
}
