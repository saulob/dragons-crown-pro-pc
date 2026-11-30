/* The executable's build identifier (tools/BuildId.cmake). */
#ifndef DCP_BUILD_ID_H
#define DCP_BUILD_ID_H

#ifdef __cplusplus
extern "C" {
#endif

extern const char kDcpBuildVersion[];
extern const char kDcpBuildId[];
extern const char kDcpBuildCompiledUtc[];
extern const char kDcpBuildConfiguration[];
extern const char kDcpBuildGitCommit[];
extern const char kDcpBuildWorkingTree[];

/* The three Build: lines, to the process log. */
void dcp_build_id_log(void);

#ifdef __cplusplus
}
#endif

#endif
