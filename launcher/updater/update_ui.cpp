#include "updater/update_ui.h"

#include <algorithm>
#include <cfloat>
#include <string>

#include <imgui.h>

#include "localization/ui_text.h"
#include "trg/platform.h"

namespace trg::update {
using dcp::Tr;
using dcp::TrValue;

namespace {

bool Visible(const UpdateSnapshot& snapshot) {
  return snapshot.state == UpdateState::kAvailable || snapshot.state == UpdateState::kDownloading ||
         snapshot.state == UpdateState::kVerifying || snapshot.state == UpdateState::kReadyToRestart ||
         snapshot.state == UpdateState::kFailed ||
         (snapshot.state == UpdateState::kChecking && snapshot.manual_check);
}

void Text(const char* text, float size, ImFont* font, const ImVec4& color) {
  ImGui::PushFont(font, size);
  ImGui::PushStyleColor(ImGuiCol_Text, color);
  ImGui::TextUnformatted(text);
  ImGui::PopStyleColor();
  ImGui::PopFont();
}

void WrappedText(const std::string& text, float size, ImFont* font, const ImVec4& color, float width) {
  ImGui::PushFont(font, size);
  ImGui::PushStyleColor(ImGuiCol_Text, color);
  ImGui::PushTextWrapPos(width);
  ImGui::TextUnformatted(text.c_str());
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
  ImGui::PopFont();
}

bool AccentButton(const char* label, const trg::Theme& theme, const ImVec2& size) {
  ImGui::PushStyleColor(ImGuiCol_Button, theme.accent);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme.accent_hot);
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(theme.accent.x * 0.85f, theme.accent.y * 0.85f,
                                                      theme.accent.z * 0.85f, 1.0f));
  ImGui::PushStyleColor(ImGuiCol_Text, theme.on_accent);
  const bool clicked = ImGui::Button(label, size);
  ImGui::PopStyleColor(4);
  return clicked;
}

}  // namespace

UpdateUiAction DrawUpdateBanner(const UpdateSnapshot& snapshot, const trg::Theme& theme, const trg::Fonts& fonts) {
  if (!Visible(snapshot)) {
    return UpdateUiAction::kNone;
  }

  const float base_size = fonts.size > 0.0f ? fonts.size : trg::layout::kTextBody;
  ImFont* base = fonts.regular ? fonts.regular : ImGui::GetFont();
  ImGui::PushFont(base, base_size);
  const float s = std::max(0.75f, ImGui::GetFontSize() / base_size);
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  const float header = trg::layout::HeaderHeight(viewport->Size.y, s);
  const float touch = trg::TouchHeight();
  const float width = touch > 0.0f ? std::min(viewport->Size.x - 2.0f * trg::layout::kMargin * s, 360.0f * s)
                                   : std::min(std::max(viewport->Size.x * 0.42f, 260.0f * s), 400.0f * s);
  const float padding = 14.0f * s;
  const ImVec2 position(viewport->Pos.x + viewport->Size.x - width - trg::layout::kMargin * s,
                        viewport->Pos.y + std::max(8.0f * s, (header - 104.0f * s) * 0.5f));

  ImGui::SetNextWindowPos(position, ImGuiCond_Always);
  ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, FLT_MAX));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, 8.0f * s));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f * s);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f * s);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 7.0f * s);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f * s, 2.0f * s));
  ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(theme.panel.x, theme.panel.y, theme.panel.z, 0.96f));
  ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(theme.accent.x, theme.accent.y, theme.accent.z, 0.55f));
  ImGui::PushStyleColor(ImGuiCol_Text, theme.text);
  ImGui::PushStyleColor(ImGuiCol_TextLink, theme.accent);
  ImGui::Begin("##dcp_update_banner", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                   ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_AlwaysAutoResize |
                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNavFocus);

  ImFont* semibold = fonts.semibold ? fonts.semibold : base;
  ImFont* regular = fonts.regular ? fonts.regular : base;
  const float title_size = 16.0f;
  const float body_size = touch > 0.0f ? 14.0f : 13.0f;
  const float button_height = touch > 0.0f ? touch : 28.0f * s;
  const float wrap_width = width - padding * 2.0f;
  UpdateUiAction action = UpdateUiAction::kNone;
  std::string title;
  std::string detail;

  switch (snapshot.state) {
    case UpdateState::kChecking:
      title = Tr("Checking for updates");
      break;
    case UpdateState::kAvailable:
      title = Tr("Update available");
      break;
    case UpdateState::kDownloading:
      title = Tr("Downloading update");
      break;
    case UpdateState::kVerifying:
      title = Tr("Verifying update");
      break;
    case UpdateState::kReadyToRestart:
      title = Tr("Update ready");
      break;
    case UpdateState::kFailed:
      title = Tr(snapshot.retry_check ? "Update check failed" : "Update failed");
      break;
    default:
      break;
  }

  if (snapshot.state == UpdateState::kAvailable && !snapshot.release_url.empty()) {
    ImGui::PushFont(semibold, title_size);
    ImGui::TextUnformatted(title.c_str());
    ImGui::PopFont();
    ImGui::PushFont(regular, touch > 0.0f ? body_size : 11.5f);
    const char* notes = Tr("Release notes");
    const float link_width = ImGui::CalcTextSize(notes).x;
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(padding, width - padding - link_width));
    if (ImGui::TextLink(notes)) {
      trg::OpenUrl(snapshot.release_url);
    }
    ImGui::PopFont();
  } else {
    Text(title.c_str(), title_size, semibold, theme.text);
  }

  if (snapshot.state == UpdateState::kChecking) {
    WrappedText(Tr("Contacting GitHub..."), body_size, regular, theme.dim, wrap_width);
  } else if (snapshot.state == UpdateState::kAvailable) {
    detail = Tr("Version ") + snapshot.latest_version + Tr(" is available");
    WrappedText(detail, body_size, regular, theme.dim, wrap_width);
    detail = Tr("You are using ") + snapshot.current_version;
    WrappedText(detail, body_size, regular, theme.dim, wrap_width);
    ImGui::Dummy(ImVec2(0.0f, 4.0f * s));
    if (snapshot.install_supported) {
      if (AccentButton(Tr("UPDATE NOW"), theme, ImVec2(-FLT_MIN, button_height))) {
        action = UpdateUiAction::kDownload;
      }
    } else {
      WrappedText(Tr(snapshot.install_unsupported_reason.empty() ? "Automatic installation is not available."
                                                                 : snapshot.install_unsupported_reason),
                  body_size, regular, theme.dim, wrap_width);
    }
  } else if (snapshot.state == UpdateState::kDownloading) {
    detail = snapshot.progress >= 0.0f
                 ? Tr("Downloading update ") +
                       std::to_string(int(std::clamp(snapshot.progress, 0.0f, 1.0f) * 100.0f + 0.5f)) + "%"
                 : Tr("Downloading update");
    WrappedText(detail, body_size, regular, theme.dim, wrap_width);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, theme.accent);
    ImGui::ProgressBar(std::clamp(snapshot.progress, 0.0f, 1.0f), ImVec2(-FLT_MIN, 6.0f * s), "");
    ImGui::PopStyleColor();
  } else if (snapshot.state == UpdateState::kVerifying) {
    WrappedText(Tr("Checking the download and preparing the files."), body_size, regular, theme.dim, wrap_width);
  } else if (snapshot.state == UpdateState::kReadyToRestart) {
    detail = Tr("Version ") + snapshot.latest_version + Tr(" is ready. The launcher will restart.");
    WrappedText(detail, body_size, regular, theme.dim, wrap_width);
    ImGui::Dummy(ImVec2(0.0f, 4.0f * s));
    if (AccentButton(Tr("RESTART TO UPDATE"), theme, ImVec2(-FLT_MIN, button_height))) {
      action = UpdateUiAction::kRestart;
    }
  } else if (snapshot.state == UpdateState::kFailed) {
    WrappedText(TrValue(snapshot.retry_check ? "Check your connection and try again." : snapshot.error), body_size,
                regular, theme.dim, wrap_width);
    if (snapshot.retry_available) {
      ImGui::Dummy(ImVec2(0.0f, 4.0f * s));
      if (AccentButton(Tr("RETRY"), theme, ImVec2(-FLT_MIN, button_height))) {
        action = UpdateUiAction::kRetry;
      }
    }
  }

  ImGui::End();
  ImGui::PopStyleColor(4);
  ImGui::PopStyleVar(5);
  ImGui::PopFont();
  return action;
}

}  // namespace trg::update
