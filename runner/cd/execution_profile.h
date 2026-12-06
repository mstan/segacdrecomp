#ifndef SEGACD_EXECUTION_PROFILE_H
#define SEGACD_EXECUTION_PROFILE_H
/* The shared builder exposes hle (default), lle and qa-stop named builds.
 * Direct engine consumers also get counted HLE fallback without a switch. */
#ifndef GENESIS_QA_STOP
#define GENESIS_QA_STOP 0
#endif
#ifndef GENESIS_LLE_BUILD
#define GENESIS_LLE_BUILD 0
#endif
#ifndef SEGACD_ENABLE_QA
#define SEGACD_ENABLE_QA 1
#endif
#endif
