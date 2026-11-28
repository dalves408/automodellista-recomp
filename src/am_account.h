/* am_account.h -- Insignia account recovery through Auto Modellista's own XOnline
 * (see am_account.c). Ported from CounterStrikeXB's cs_account.c and Halo 2's
 * h2_account.c (insignia-support/examples). */
#ifndef AM_ACCOUNT_H
#define AM_ACCOUNT_H

#include <stdint.h>

/* Results, also the process exit code of a recovery run (AM_ACCT=recover);
 * Setup Insignia shows each one (recover_result). */
enum {
    AM_ACCT_OK = 0,
    AM_ACCT_ERR_INPUT = 10,   /* no gamertag / number on the input pipe */
    AM_ACCT_ERR_LOGON = 11,   /* the console did not sign in */
    AM_ACCT_ERR_NETWORK = 12, /* no answer, or the request failed */
    AM_ACCT_ERR_REFUSED = 13, /* Insignia refused (wrong gamertag or number) */
    AM_ACCT_ERR_SAVE = 14,    /* the account could not be written */
    AM_ACCT_ERR_FULL = 15,    /* all eight account slots in use */
    AM_ACCT_ERR_OTHER = 19
};

int am_account_enabled(void);                /* AM_ACCT=recover (or reserve) */
/* recomp_lookup_manual's hook: the account step on KeQuerySystemTime, and the
 * account thread's routine. NULL for every other address. */
void (*am_account_override(uint32_t xbox_va))(void);

/* The account thread's routine: a synthetic kernel-range address that
 * PsCreateSystemThreadEx is given and recomp_lookup_manual maps back here. */
#define AM_ACCOUNT_THREAD_VA 0xFEACC000u

#endif
