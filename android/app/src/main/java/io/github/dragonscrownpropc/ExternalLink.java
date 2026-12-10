// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.widget.Toast;

/**
 * The launcher's external links (trg::OpenUrl on the desktop): an https page opens in the default browser or another app
 * that handles it, and anything that cannot open shows its address to copy. Called on the UI thread.
 */
final class ExternalLink {
    private ExternalLink() {}

    static Intent viewIntent(String target) {
        return new Intent(Intent.ACTION_VIEW, Uri.parse(target)).addCategory(Intent.CATEGORY_BROWSABLE);
    }

    /** The error dialog when the link could not be opened; null when the browser took it. */
    static AlertDialog open(Activity activity, String target, AndroidText text) {
        boolean web = LinkTarget.isWebLink(target);
        if (web) {
            try {
                activity.startActivity(viewIntent(target));
                return null;
            } catch (ActivityNotFoundException | SecurityException e) {
                // no browser or app handles https links on this device
            }
        }
        return unavailable(activity, target, text, web);
    }

    private static AlertDialog unavailable(Activity activity, String target, AndroidText text, boolean web) {
        String reason = web ? text.t("No browser or app on this device can open this link.")
                : text.t("This address cannot be opened on Android.");
        return new AlertDialog.Builder(activity)
                .setTitle(text.t("Link not opened"))
                .setMessage(reason + "\n\n" + target)
                .setNegativeButton(text.t("Close"), null)
                .setPositiveButton(text.t("Copy link"), (dialog, which) -> {
                    ClipboardManager clipboard = (ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE);
                    if (clipboard == null) return;
                    clipboard.setPrimaryClip(ClipData.newPlainText("link", target));
                    Toast.makeText(activity, text.t("Link copied"), Toast.LENGTH_SHORT).show();
                }).show();
    }
}
