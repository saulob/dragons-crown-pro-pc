package io.github.dragonscrownpropc;

/** One launcher navigation axis, driven by the D-pad hat or else the left stick. */
final class PadAxis {
    // A stick resting near one threshold must not repeat the step.
    private static final float PRESS = 0.6f;
    private static final float RELEASE = 0.4f;

    private int held;

    /** -1 or 1 once for each new direction, otherwise 0. */
    int step(float hat, float stick) {
        int now = Math.round(hat);
        if (now == 0) {
            float threshold = held != 0 && Math.signum(stick) == held ? RELEASE : PRESS;
            if (Math.abs(stick) >= threshold) now = stick < 0 ? -1 : 1;
        }
        if (now == held) return 0;
        held = now;
        return now;
    }
}
