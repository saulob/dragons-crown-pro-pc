// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Manual Vulkan smoke test in the ":native" process. The native render thread draws an animated pattern with the
 * frame number on whatever surface this activity has, pauses while it is not visible (another app in front, screen
 * off) and continues on a recreated surface. It ends after 60 s of visible rendering, with Back or with "Finish test";
 * the summary is shown here and returned to the launcher. Stopping runs off the main thread.
 */
public final class VulkanSmokeActivity extends Activity implements SurfaceHolder.Callback {
    static final String EXTRA_LOG = "log";
    static final String EXTRA_RESULT = "result";
    private static final String OP = "Vulkan smoke test";
    private static final long POLL_MS = 250;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable poll = this::poll;
    private String log = "";
    private boolean started;
    private boolean stopping;
    private boolean delivered;
    private String result;
    private SurfaceView surface;
    private TextView status;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        String path = getIntent().getStringExtra(EXTRA_LOG);
        log = path == null ? "" : path;
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        String error = NativeWorkerService.ensureNative(this, log);
        if (error != null) {
            result = error;
            deliver();
            return;
        }
        setContentView(layout());
        NativeWorkerService.mark(log, "BEGIN " + OP);
        started = NativeBridge.nativeSmokeStart();
        if (!started) {
            result = "did not start: a previous smoke test is still running in this process";
            NativeWorkerService.mark(log, "END " + OP + ": " + result);
            status.setText(result + "\nBack returns to the launcher.");
            return;
        }
        surface.getHolder().addCallback(this);
        handler.post(poll);
    }

    private View layout() {
        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        surface = new SurfaceView(this);
        root.addView(surface, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT));
        LinearLayout panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackgroundColor(0xB0000000);
        int pad = (int) (12 * getResources().getDisplayMetrics().density);
        panel.setPadding(pad, pad, pad, pad);
        status = new TextView(this);
        status.setTextColor(Color.WHITE);
        status.setText("Starting the Vulkan smoke test...");
        panel.addView(status);
        Button finishButton = new Button(this);
        finishButton.setText("Finish test");
        finishButton.setOnClickListener(v -> finishTest());
        panel.addView(finishButton);
        root.addView(panel, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM | Gravity.START));
        return root;
    }

    private void poll() {
        if (!started || stopping) return;
        String text = NativeBridge.nativeSmokeStatus();
        boolean done = text.startsWith("done");
        String body = text.substring(text.indexOf('\n') + 1);
        if (done) {
            surface.setVisibility(View.GONE);
            status.setText("Vulkan smoke test ended\n" + body + "\nBack or Finish test returns to the launcher.");
            return;
        }
        status.setText(body + "\nBack or Finish test ends the test.");
        handler.postDelayed(poll, POLL_MS);
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        if (started && !stopping) NativeBridge.nativeSmokeWindow(holder.getSurface());
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        if (started && !stopping) NativeBridge.nativeSmokeWindow(holder.getSurface());
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        if (started && !NativeBridge.nativeSmokeWindow(null))
            NativeWorkerService.mark(log, OP + ": the renderer did not release the destroyed surface within 1.5 s");
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (started) NativeBridge.nativeSmokeVisible(true);
    }

    @Override
    protected void onPause() {
        if (started) NativeBridge.nativeSmokeVisible(false);
        super.onPause();
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        finishTest();
    }

    @Override
    public void finish() {
        finishTest();
    }

    /** Stops the render thread off the main thread, then returns the summary to the launcher. */
    private void finishTest() {
        if (!started) {
            deliver();
            return;
        }
        if (stopping) return;
        stopping = true;
        handler.removeCallbacks(poll);
        status.setText("Stopping the Vulkan smoke test...");
        new Thread(() -> {
            String summary = NativeBridge.nativeSmokeStop();
            NativeWorkerService.mark(log, "END " + OP + ": " + summary);
            runOnUiThread(() -> {
                result = summary;
                deliver();
            });
        }, "dcp-smoke-stop").start();
    }

    private void deliver() {
        if (delivered) return;
        delivered = true;
        setResult(RESULT_OK, new Intent().putExtra(EXTRA_RESULT, result == null ? "no result" : result));
        super.finish();
    }

    @Override
    protected void onDestroy() {
        handler.removeCallbacks(poll);
        if (started && !stopping) {
            stopping = true;
            String summary = NativeBridge.nativeSmokeStop();
            NativeWorkerService.mark(log, "END " + OP + " (activity destroyed): " + summary);
        }
        super.onDestroy();
    }
}
