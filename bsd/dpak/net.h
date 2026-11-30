#ifndef DPAK_NET_H
#define DPAK_NET_H

/* Return 0 on success, -1 on error. dest must be a new pathname. */
extern int dp_fetch();
extern int dp_fetch_package(); /* Same, with progress on stdout. */
extern int dp_sha256();  /* (path, hex): hex points to 65 bytes. */
extern int psha256();  /* (path, hex, expected_length): progress enabled. */
extern void pmstart(), pmshow();
extern int dp_verify();  /* (indexpath, sigpath, trusted_modulus_path) */

#endif
