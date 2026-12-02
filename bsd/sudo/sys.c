/*
 * sudo for 2.11BSD - questions only the kernel can answer.
 *
 * Kept apart from the rest because <sys/sysctl.h> drags in many kernel
 * headers, which the native compiler has limited room for.
 */

#include <sys/param.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/sysctl.h>
#include <stdlib.h>
#include <string.h>
#ifndef pdp11
#include <unistd.h>
#endif

/*
 * Device number of the caller's controlling terminal, taken from the
 * process table, not from a descriptor the caller could have redirected.
 * Returns 0 and fills in *devp, or -1 if the kernel cannot say.
 */
int
sys_ttydev(devp)
long *devp;
{
#ifdef KERN_PROC_PID
	struct kinfo_proc kp;
	int mib[4];
	size_t size;

	mib[0] = CTL_KERN;
	mib[1] = KERN_PROC;
	mib[2] = KERN_PROC_PID;
	mib[3] = getpid();
	size = sizeof(kp);
	if (sysctl(mib, 4, (char *)&kp, &size, (char *)0, 0) < 0 ||
	    size < sizeof(kp))
		return -1;
	*devp = (long)kp.kp_eproc.e_tdev;
	return 0;
#else
	return -1;
#endif
}

/* When the system came up, or 0 if unknown. */
long
sys_boottime()
{
#ifdef KERN_BOOTTIME
	struct timeval tv;
	int mib[2];
	size_t size;

	mib[0] = CTL_KERN;
	mib[1] = KERN_BOOTTIME;
	size = sizeof(tv);
	if (sysctl(mib, 2, (char *)&tv, &size, (char *)0, 0) < 0)
		return 0L;
	return (long)tv.tv_sec;
#else
	return 0L;
#endif
}

/* Bytes exec accepts for arguments and environment together, or 0 if unknown. */
long
sys_argmax()
{
#ifdef NCARGS
	return (long)NCARGS;
#else
	return 0L;
#endif
}

/* Name of a character device under /dev, or 0. */
char *
sys_devname(dev)
long dev;
{
	char *p;
#ifdef pdp11
	struct stat st;

	/* devname() complains on stderr if its database is missing */
	if (stat("/var/run/dev.pag", &st) < 0)
		return 0;
#endif
	p = devname((dev_t)dev, S_IFCHR);
	if (p == 0 || *p == 0 || *p == '?' || *p == '#')
		return 0;
	return p;
}
