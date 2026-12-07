/* NOT ORIGINAL - thug2_sdk_check (round FIX-SDK): the GameSpy SDK's patched modules (cmake/gamespy_sdk.cmake) driven
   offline. Each module's source is compiled here a second time with its socket calls renamed to in-memory fakes - no
   socket is made, nothing is resolved, sent or received: the "servers" are bytes handed to the SDK's own parsers. */
#ifndef THUG2_SDK_CHECK_H
#define THUG2_SDK_CHECK_H

#ifdef __cplusplus
extern "C" {
#endif

/* A check's result: `ok` nonzero when it holds, `what` the expectation. */
typedef void (*SdkCheckFn)(int ok, const char* what);

void sdk_check_gstats(SdkCheckFn check);  /* RT-C-03, -04, -11 */
void sdk_check_gcd(SdkCheckFn check);     /* RT-C-02 (the SDK side), -14, -20 */
void sdk_check_natneg(SdkCheckFn check);  /* RT-C-13 */
void sdk_check_ghttp(SdkCheckFn check);   /* RT-C-19 */
void sdk_check_gp(SdkCheckFn check);      /* RT-C-12 */
void sdk_check_random(SdkCheckFn check);  /* RT-C-20 */

#ifdef __cplusplus
}
#endif

#endif
