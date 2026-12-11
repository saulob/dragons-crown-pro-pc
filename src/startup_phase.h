/* The stage the process is in, kept for the crash report. */
#ifndef DCP_STARTUP_PHASE_H
#define DCP_STARTUP_PHASE_H

#ifdef __cplusplus
extern "C" {
#endif

/* `phase` must outlive the process. Nothing is logged. */
void dcp_startup_phase(const char *phase);
const char *dcp_startup_phase_current(void);

/* What a boot has reached, for the headless boot test (tools/test.ps1). Any thread, cheap, first time counts. */
typedef enum {
    DCP_MILESTONE_GUEST_ENTRY,
    DCP_MILESTONE_SYSTEM_FONT, /* sceFontOpenFontSet answered with a built-in font */
    DCP_MILESTONE_SAVE_CHECK,  /* the game asked for its save data, whatever the answer */
    DCP_MILESTONE_TITLE,       /* the title scene is being created */
    DCP_MILESTONE_COUNT
} DcpStartupMilestone;
void dcp_startup_milestone(DcpStartupMilestone milestone);
/* Milliseconds from the first milestone to `milestone`, or -1 while it is not reached. */
long long dcp_startup_milestone_ms(DcpStartupMilestone milestone);
const char *dcp_startup_milestone_name(DcpStartupMilestone milestone);
/* `report` runs once, when the game window closes and before the process exits. */
void dcp_startup_set_exit_report(void (*report)(void));
void dcp_startup_exit_report(void);
/* `observe` runs once, on the thread that first reaches DCP_MILESTONE_TITLE. Set it before the guest starts. */
void dcp_startup_set_title_observer(void (*observe)(void));

#ifdef __cplusplus
}
#endif

#endif
