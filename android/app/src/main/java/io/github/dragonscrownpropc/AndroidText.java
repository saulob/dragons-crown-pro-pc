// SPDX-License-Identifier: GPL-2.0-or-later
package io.github.dragonscrownpropc;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

/**
 * The Android screens' own text in the launcher's language (English or Portuguese (Brazil)), keyed by the English text,
 * as launcher/localization does for the launcher. Read from the game's dcp.ini each time a screen is built, so a change
 * on the launcher applies at once; the system language and the game's language are never used.
 */
final class AndroidText {
    static final String ENGLISH_KEY = "english";
    static final String PORTUGUESE_BRAZIL_KEY = "brazilian_portuguese";
    static final AndroidText ENGLISH = new AndroidText(false);
    static final AndroidText PORTUGUESE_BRAZIL = new AndroidText(true);

    private static final Map<String, String> PT_BR;

    static {
        Map<String, String> m = new HashMap<>();
        // Game menu
        m.put("Game menu", "Menu do jogo");
        m.put("Options (graphics, gameplay, trophies, cheats)", "Opções (gráficos, jogabilidade, troféus, trapaças)");
        m.put("Comms Wheel (online: right stick picks, Cross sends, Circle cancels)",
                "Roda de comunicação (online: o analógico direito escolhe, Xis envia, Bola cancela)");
        m.put("Touchpad right click", "Clique direito do touchpad");
        m.put("On-screen Controller", "Controle na tela");
        m.put("Show virtual controls during gameplay, even when a physical controller is connected",
                "Mostra os controles virtuais durante o jogo, mesmo com um controle físico conectado");
        m.put("Show Settings Button", "Mostrar botão de configurações");
        m.put("The ≡ button at the top of the screen. When Off, open this menu with the Android Back gesture or button; the launcher's Controls page turns it back on",
                "O botão ≡ no alto da tela. Desligado, abra este menu com o gesto ou o botão Voltar do Android; a página Controles do launcher o liga de novo");
        m.put("On", "Ligado");
        m.put("Off", "Desligado");
        m.put("Opacity", "Opacidade");
        m.put("Size", "Tamanho");
        m.put("Cursor sensitivity (right stick)", "Sensibilidade do cursor (analógico direito)");
        m.put("Direct Touch (the game's pointer follows your finger)", "Toque direto (o ponteiro do jogo segue o seu dedo)");
        m.put("Pointer above the finger", "Ponteiro acima do dedo");
        m.put("Floating left stick (appears under the thumb on the left half)",
                "Analógico esquerdo flutuante (aparece sob o polegar na metade esquerda)");
        m.put("Edit controller layout", "Editar layout do controle");
        m.put("Reset controller layout", "Redefinir layout do controle");
        m.put("Reset controller layout?", "Redefinir o layout do controle?");
        m.put("All buttons go back to their default places, sizes and opacity.",
                "Todos os botões voltam às posições, aos tamanhos e à opacidade padrão.");
        m.put("All buttons go back to their default places and sizes.",
                "Todos os botões voltam às posições e aos tamanhos padrão.");
        m.put("Cancel", "Cancelar");
        m.put("Reset", "Redefinir");
        m.put("Resume", "Continuar");
        m.put("Exit Game", "Sair do jogo");
        m.put("Exit the game?", "Sair do jogo?");
        m.put("The game closes after any save in progress, as the title menu's Exit Game.",
                "O jogo fecha depois de concluir o salvamento em andamento, como o Sair do jogo do menu principal.");
        m.put("Exit", "Sair");
        // Layout editor and game screen
        m.put("RESET", "PADRÃO");
        m.put("DONE", "CONCLUIR");
        m.put("Drag a button to move and select it", "Arraste um botão para movê-lo e selecioná-lo");
        m.put("Drag to move · −/+ to resize · DONE when finished",
                "Arraste para mover · −/+ para redimensionar · CONCLUIR ao terminar");
        m.put("On-screen PlayStation controller", "Controle PlayStation na tela");
        m.put("On-screen Xbox controller", "Controle Xbox na tela");
        m.put("Enter text", "Digite o texto");
        m.put("OK", "OK");
        m.put("Back returns to the launcher.", "Voltar retorna ao launcher.");
        // Launcher screen
        m.put("Hide keyboard", "Ocultar teclado");
        m.put("Link not opened", "Link não aberto");
        m.put("No browser or app on this device can open this link.",
                "Nenhum navegador ou app neste dispositivo consegue abrir este link.");
        m.put("This address cannot be opened on Android.", "Este endereço não pode ser aberto no Android.");
        m.put("Copy link", "Copiar link");
        m.put("Link copied", "Link copiado");
        m.put("Close", "Fechar");
        m.put("The launcher could not start; the session log has the reason.",
                "O launcher não conseguiu iniciar; o registro da sessão tem o motivo.");
        m.put("Open recovery tools", "Abrir ferramentas de recuperação");
        // Recovery tools
        m.put("Recovery tools", "Ferramentas de recuperação");
        m.put("Check and diagnose the game outside the launcher. Each action runs in a separate process.",
                "Verifique e diagnostique o jogo fora do launcher. Cada ação é executada em um processo separado.");
        m.put("Installed game information", "Informações do jogo instalado");
        m.put("Check installed game", "Verificar jogo instalado");
        m.put("Device diagnostics", "Diagnóstico do dispositivo");
        m.put("Vulkan capability report", "Relatório de recursos do Vulkan");
        m.put("Export diagnostic log", "Exportar registro de diagnóstico");
        m.put("Log copy for USB (Download)", "Cópia dos registros para USB (Download)");
        m.put("While on, a filtered copy of the session logs is kept in Download/DragonsCrownProPC/Logs "
                + "for collecting over USB; return to the launcher to fill it. Other apps that open Downloads can read it.",
                "Enquanto ligada, uma cópia filtrada dos registros das sessões fica em Download/DragonsCrownProPC/Logs "
                + "para ser coletada por USB; volte ao launcher para preenchê-la. Outros apps que abrem Downloads podem lê-la.");
        m.put("Back to the launcher", "Voltar ao launcher");
        m.put("Cancel the running operation", "Cancelar a operação em andamento");
        m.put("Stop the operation now", "Parar a operação agora");
        m.put("Idle", "Ocioso");
        m.put("Wait for the running operation to finish.", "Aguarde a operação em andamento terminar.");
        m.put("Running…", "Executando…");
        m.put("Already installed", "Já instalado");
        m.put("Reinstall", "Reinstalar");
        m.put("Keep the installation", "Manter a instalação");
        m.put("%s is already installed and ready.\n\nReinstall extracts and prepares the whole package again, which takes "
                + "several minutes. The current installation stays in place until the new one is complete and verified; a "
                + "failed or cancelled reinstall leaves it unchanged.",
                "%s já está instalado e pronto.\n\nReinstalar extrai e prepara o pacote inteiro de novo, o que leva vários "
                + "minutos. A instalação atual continua no lugar até a nova estar completa e verificada; uma reinstalação "
                + "com falha ou cancelada a deixa inalterada.");
        m.put("This build", "Esta versão");
        // Installation progress
        m.put("Reading game metadata", "Lendo os metadados do jogo");
        m.put("Validating source", "Validando a origem");
        m.put("Extracting or importing files", "Extraindo ou importando arquivos");
        m.put("Preparing executable", "Preparando o executável");
        m.put("Generating runtime data", "Gerando dados de execução");
        m.put("Validating installation", "Validando a instalação");
        m.put("Activating installation", "Ativando a instalação");
        m.put("Starting…", "Iniciando…");
        m.put("Stage %d of %d: %s", "Etapa %d de %d: %s");
        m.put("Game: ", "Jogo: ");
        m.put("File: ", "Arquivo: ");
        m.put("Processed: %s of %s (%d%%)", "Processado: %s de %s (%d%%)");
        m.put("Speed: %.1f MiB/s", "Velocidade: %.1f MiB/s");
        m.put(", about %s left", ", cerca de %s restantes");
        m.put(", ETA: Calculating", ", tempo restante: calculando");
        m.put("Speed: Calculating, ETA: Calculating", "Velocidade: calculando, tempo restante: calculando");
        m.put("Elapsed: %d:%02d", "Decorrido: %d:%02d");
        m.put("Result: ", "Resultado: ");
        m.put("Time: %d:%02d", "Tempo: %d:%02d");
        m.put("Installed", "Instalado");
        m.put("Cancelled; the previous installation is unchanged", "Cancelado; a instalação anterior não foi alterada");
        m.put("Failed; the previous installation is unchanged", "Falhou; a instalação anterior não foi alterada");
        m.put("Failed: %s; the previous installation is unchanged", "Falhou: %s; a instalação anterior não foi alterada");
        PT_BR = Collections.unmodifiableMap(m);
    }

    private final boolean portuguese;

    private AndroidText(boolean portuguese) {
        this.portuguese = portuguese;
    }

    boolean portuguese() {
        return portuguese;
    }

    /** The text for English `english`; English when it has no translation. */
    String t(String english) {
        if (!portuguese) return english;
        String text = PT_BR.get(english);
        return text != null ? text : english;
    }

    static Map<String, String> portugueseBrazilTable() {
        return PT_BR;
    }

    /** The launcher's rule (LauncherLanguageKey): the game's text language when it is English or Portuguese (Brazil), else
     *  the language last chosen for the launcher. */
    static AndroidText fromSettings(String ini) {
        String game = value(ini, "text_language");
        if (ENGLISH_KEY.equals(game) || PORTUGUESE_BRAZIL_KEY.equals(game)) {
            return PORTUGUESE_BRAZIL_KEY.equals(game) ? PORTUGUESE_BRAZIL : ENGLISH;
        }
        return PORTUGUESE_BRAZIL_KEY.equals(value(ini, "launcher_language")) ? PORTUGUESE_BRAZIL : ENGLISH;
    }

    /** From `game`/user/dcp.ini; English without one. */
    static AndroidText of(File game) {
        try {
            return fromSettings(new String(Files.readAllBytes(new File(new File(game, "user"), "dcp.ini").toPath()),
                    StandardCharsets.UTF_8));
        } catch (IOException | RuntimeException e) {
            return ENGLISH;
        }
    }

    static AndroidText of(String game) {
        return game == null || game.isEmpty() ? ENGLISH : of(new File(game));
    }

    static String value(String ini, String key) {
        if (ini == null) return "";
        for (String line : ini.split("\n")) {
            int equals = line.indexOf('=');
            if (equals < 0 || !line.substring(0, equals).trim().equals(key)) continue;
            return line.substring(equals + 1).trim();
        }
        return "";
    }
}
