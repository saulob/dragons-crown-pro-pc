// SPDX-License-Identifier: GPL-2.0-or-later
// Headless tests of the Android screens' language (AndroidText). Run by AndroidDiagnosticsTests.
package io.github.dragonscrownpropc;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

final class AndroidTextTests {
    private AndroidTextTests() {}

    private static void check(boolean ok, String what) {
        AndroidDiagnosticsTests.check(ok, "android text: " + what);
    }

    static void run(File dir) throws IOException {
        if (!dir.mkdirs()) throw new IOException("cannot create " + dir);
        launcherLanguageRule();
        settingsFile(dir);
        translations();
        formats();
        installText();
        links();
    }

    private static void launcherLanguageRule() {
        check(AndroidText.fromSettings("text_language = brazilian_portuguese\n").portuguese(),
                "the game in Portuguese (Brazil) puts the Android screens in it");
        check(!AndroidText.fromSettings("text_language = english\nlauncher_language = brazilian_portuguese\n").portuguese(),
                "the game in English keeps them in English");
        check(AndroidText.fromSettings("text_language = japanese\nlauncher_language = brazilian_portuguese\n").portuguese(),
                "another game language follows the launcher's last language");
        check(!AndroidText.fromSettings("text_language = japanese\n").portuguese() && !AndroidText.fromSettings("").portuguese()
                && !AndroidText.fromSettings(null).portuguese(), "without a choice the screens are English");
        check(!AndroidText.fromSettings("[launcher]\nlauncher_language_extra = brazilian_portuguese\n").portuguese(),
                "only the exact key counts");
    }

    private static void settingsFile(File dir) throws IOException {
        File game = new File(dir, "game");
        check(AndroidText.of(game) == AndroidText.ENGLISH && AndroidText.of("") == AndroidText.ENGLISH,
                "a game without settings is English");
        File user = new File(game, "user");
        if (!user.mkdirs()) throw new IOException("cannot create " + user);
        Files.write(new File(user, "dcp.ini").toPath(),
                "text_language = brazilian_portuguese\n".getBytes(StandardCharsets.UTF_8));
        check(AndroidText.of(game) == AndroidText.PORTUGUESE_BRAZIL, "the game's dcp.ini is read each time");
        Files.write(new File(user, "dcp.ini").toPath(), "text_language = english\n".getBytes(StandardCharsets.UTF_8));
        check(AndroidText.of(game.getPath()) == AndroidText.ENGLISH, "and a change applies at once");
    }

    private static void translations() {
        AndroidText pt = AndroidText.PORTUGUESE_BRAZIL;
        check("Resume".equals(AndroidText.ENGLISH.t("Resume")), "English is the key itself");
        check("Continuar".equals(pt.t("Resume")) && "Sair do jogo".equals(pt.t("Exit Game"))
                && "Ocultar teclado".equals(pt.t("Hide keyboard")) && "Opacidade".equals(pt.t("Opacity")),
                "the game menu, Exit Game and Hide keyboard are translated");
        check("No such text".equals(pt.t("No such text")), "untranslated text stays English");
        for (Map.Entry<String, String> row : AndroidText.portugueseBrazilTable().entrySet()) {
            check(!row.getValue().isEmpty(), "every row has a translation: " + row.getKey());
        }
    }

    private static void links() {
        for (String url : new String[] {"https://github.com/saulob", "https://github.com/sponsors/saulob",
                "https://github.com/saulob/dragons-crown-pro-pc/releases/tag/v1.7.0", "https://example.org?x=1#top"}) {
            check(LinkTarget.isWebLink(url), "an https page opens: " + url);
        }
        for (String url : new String[] {null, "", "https://", "https:///x", "http://github.com", "file:///data/log.txt",
                "/data/user/0/app/files/dcp_android_001.log", "intent://x#Intent;end", "javascript:alert(1)",
                "https://github.com/a b", "https://trusted.example@evil.example/", "https://github.com/é",
                "https://github.com/\n", "https://" + "a".repeat(LinkTarget.MAX_LENGTH)}) {
            check(!LinkTarget.isWebLink(url), "not opened as a web link: " + url);
        }
        AndroidText pt = AndroidText.PORTUGUESE_BRAZIL;
        for (String key : new String[] {"Link not opened", "No browser or app on this device can open this link.",
                "This address cannot be opened on Android.", "Copy link", "Link copied", "Close"}) {
            check(!key.equals(pt.t(key)) && key.equals(AndroidText.ENGLISH.t(key)), "the link error is translated: " + key);
        }
        for (String removed : new String[] {"Stop game", "Stop the game?", "Unsaved progress is lost."}) {
            check(!AndroidText.portugueseBrazilTable().containsKey(removed), "the removed Stop game text is gone: " + removed);
        }
    }

    private static final Pattern FORMAT = Pattern.compile("%(?:\\d+\\$)?[-#+ 0,(]*\\d*(?:\\.\\d+)?[a-zA-Z%]");

    private static String specifiers(String text) {
        StringBuilder out = new StringBuilder();
        Matcher m = FORMAT.matcher(text);
        while (m.find()) out.append(m.group()).append(' ');
        return out.toString();
    }

    /** A translated format string takes the same arguments in the same order, so String.format cannot throw. */
    private static void formats() {
        for (Map.Entry<String, String> row : AndroidText.portugueseBrazilTable().entrySet()) {
            check(specifiers(row.getKey()).equals(specifiers(row.getValue())), "same format arguments: " + row.getKey());
        }
    }

    private static void installText() {
        InstallProgress progress = new InstallProgress();
        progress.stage(1, null);
        progress.source("CUSA10454");
        String english = progress.text("Import PKG", 61_000);
        check(english.contains("Stage 1 of 7: Reading game metadata") && english.contains("Game: CUSA10454")
                && english.endsWith("Elapsed: 1:01"), "the English progress is unchanged");
        String portuguese = progress.text("Importar PKG", 61_000, AndroidText.PORTUGUESE_BRAZIL);
        check(portuguese.contains("Etapa 1 de 7: Lendo os metadados do jogo") && portuguese.contains("Jogo: CUSA10454")
                && portuguese.endsWith("Decorrido: 1:01"), "the progress follows the launcher's language");
        check(InstallProgress.finished("Importar PKG", "Instalado", 5_000, AndroidText.PORTUGUESE_BRAZIL)
                .contains("Resultado: Instalado\nTempo: 0:05"), "and so does its result");
        check("Cancelado; a instalação anterior não foi alterada".equals(NativeOperation.installHeadline(
                NativeOperation.Outcome.CANCELLED, "", AndroidText.PORTUGUESE_BRAZIL)), "the install headline too");
    }
}
