/* sched.h: the one network task (FSD §7). Owns every fetch, so only one TLS
 * request runs at a time. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
void sched_start(void);
void sched_register_words(void);
#ifdef __cplusplus
}
#endif
