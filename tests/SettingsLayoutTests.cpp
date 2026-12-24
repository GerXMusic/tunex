// V2 0.2.x (D-420) - Ajustes sin recorte ni parpadeo.
//
// Criterio escrito antes de medir (DECISIONES.md, D-420):
//   - General minimo 600x540; Audio 780x720; el overlay no encoge el contenido
//     por debajo: lo mete en un Viewport y deja barras.
//   - Con el minimo, todo control visible queda dentro del componente, sin
//     solapes, y la descripcion del dispositivo (DirectML incluida) cabe
//     entera.
//   - Redimensionar no cambia ningun valor (dispositivo, GPU, detector,
//     toggles de depuracion).
//
// El antiparpadeo es visual (V5); aqui se fija que el componente este
// buffereado y que el layout sea estable.

#include "../Source/UI/SettingsComponent.h"
#include "../Source/UI/SettingsOverlay.h"
#include "../Source/UI/SettingsShortcuts.h"
#include "../Source/Models/Project.h"
#include "../Source/Utils/Core/Localization.h"
#include "../Source/Domain/NoteNaming.h"
#include "../Source/Utils/Core/OnnxRuntime.h"
#include "../Source/Utils/Settings/SettingsManager.h"
#include "../Source/Utils/UI/Theme.h"
#include "TestAssert.h"

#include <onnxruntime_cxx_api.h>
#include <cmath>
#include <cstdio>
#include <functional>

namespace {

bool isInside(const juce::Rectangle<int> &outer,
              const juce::Rectangle<int> &inner) {
  return outer.contains(inner);
}

const char *childName(const juce::Component &child) {
  if (dynamic_cast<const juce::Label *>(&child) != nullptr)
    return "label";
  if (dynamic_cast<const juce::ComboBox *>(&child) != nullptr)
    return "combo";
  if (dynamic_cast<const juce::ToggleButton *>(&child) != nullptr)
    return "toggle";
  if (dynamic_cast<const juce::TextButton *>(&child) != nullptr)
    return "button";
  return "other";
}

void checkLayoutAt(SettingsComponent &component, const char *where) {  const auto bounds = component.getLocalBounds();
  std::vector<juce::Rectangle<int>> rowItems;

  for (int i = 0; i < component.getNumChildComponents(); ++i) {
    auto *child = component.getChildComponent(i);
    if (child == nullptr || !child->isVisible())
      continue;

    const auto area = child->getBounds();
    CHECK(!area.isEmpty());
    if (!isInside(bounds, area)) {
      std::printf("  FAIL %s: %s fuera del componente: %d,%d %dx%d\n", where,
                  childName(*child), area.getX(), area.getY(), area.getWidth(),
                  area.getHeight());
      CHECK(false);
    }

    // The tab buttons live in the sidebar and the title above the card; the
    // rows and the info card share the card area, so they must not overlap.
    const auto *label = dynamic_cast<juce::Label *>(child);
    const bool isChrome =
        dynamic_cast<juce::TextButton *>(child) != nullptr ||
        (label != nullptr && label->getText() == TR("settings.title"));
    // 0.6.12: the non-interactive Hz suffix is intentionally drawn inside the
    // reference field; it is checked separately against the field bounds.
    const bool isUnitOverlay =
        label != nullptr && label->getText() == "Hz";
    if (!isChrome && !isUnitOverlay)
      rowItems.push_back(area);
  }

  for (size_t i = 0; i < rowItems.size(); ++i)
    for (size_t j = i + 1; j < rowItems.size(); ++j)
      if (rowItems[i].intersects(rowItems[j])) {
        std::printf("  FAIL %s: solape de filas %zu y %zu\n", where, i, j);
        CHECK(false);
      }

  const auto info = component.getInfoLabelBounds();
  if (!info.isEmpty()) {
    CHECK(!info.isEmpty());
    CHECK(info.getHeight() >= component.getInfoTextRequiredHeight());
    CHECK(info.getBottom() <= bounds.getBottom());

    // The DirectML help must fit whole at the label's real width, even when
    // another device is selected.
    const int required = SettingsComponent::measureWrappedTextHeight(
        TR("settings.directml_desc"), AppFont::getFont(15.0f), info.getWidth());
    if (required > info.getHeight()) {
      std::printf("  FAIL %s: DirectML necesita %d px, hay %d\n", where,
                  required, info.getHeight());
      CHECK(false);
    }
  }
}

} // namespace

int main(int argc, char **argv) {
  juce::ScopedJuceInitialiser_GUI gui;
  Ort::InitApi(OrtGetApiBase()->GetApi(ORT_API_VERSION));
  Localization::getInstance().setLanguage("es");

  SettingsManager manager;
  SettingsComponent component(&manager, nullptr);
  CHECK(component.isPluginMode());
  // Preserve the machine's persisted preferences: this test writes through the
  // real config file, so every value it changes is restored before returning.
  const int initialPitch = component.getReferencePitchHz();
  const int initialGrid = component.getDefaultGridDivision();
  const int initialTheme = component.getThemeMode();
  const int initialHue = component.getAccentHue();
  const int initialSaturation = component.getThemeSaturation();
  const int initialContrast = component.getThemeContrast();
  const int initialBrightness = component.getThemeBrightness();
  const bool initialNotation = component.getNotationSolfege();

  const auto minimum = component.getMinimumContentSize();
  const auto preferred = component.getPreferredContentSize();
  CHECK(minimum.width >= 580);
  CHECK(minimum.height >= 480);
  CHECK(preferred.width < 640); // 0.6.8: settings card is narrower (600 px).
  CHECK(preferred.height >= minimum.height);
  CHECK(preferred.width >= minimum.width);
  CHECK(preferred.height >= minimum.height);
  CHECK(component.hasTabs());
  CHECK(component.getActiveTabIndex() == 0);
  // General has no debug toggles and no device rows anymore.
  CHECK(!component.getInfoLabelBounds().isEmpty() == false);

  // 0.5.9 (D-500): la fila Idioma existe en General y aplica en caliente.
  CHECK(component.hasLanguageControl());
  CHECK(component.getLanguageComboBox().isVisible());
  CHECK(component.getLanguageComboBox().getNumItems() >= 2);
  component.applyLanguageSelection("en");
  CHECK(Localization::getInstance().getLanguage() == "en");
  component.applyLanguageSelection("es");
  CHECK(Localization::getInstance().getLanguage() == "es");

  // General: C-D-E / Do-Re-Mi is the same scale with another spelling.
  component.getNotationComboBox().setSelectedId(2, juce::sendNotificationSync);
  CHECK(component.getNotationSolfege());
  CHECK(NoteNaming::useSolfege());
  CHECK(NoteNaming::pitchClassName(1) == "Do#");
  CHECK(NoteNaming::pitchClassName(0) == "Do");
  component.getNotationComboBox().setSelectedId(initialNotation ? 2 : 1,
                                                juce::sendNotificationSync);
  CHECK(component.getNotationSolfege() == initialNotation);
  CHECK(NoteNaming::pitchClassName(1) == (initialNotation ? "Do#" : "C#"));

  const auto deviceBefore = component.getSelectedDevice();
  const auto gpuBefore = component.getGPUDeviceId();
  const auto detectorBefore = component.getPitchDetectorType();

  component.setSize(minimum.width, minimum.height);
  checkLayoutAt(component, "general minimo");
  component.setSize(preferred.width, preferred.height);
  checkLayoutAt(component, "general preferido");

  // Motor: reference pitch and default grid are persisted values; changing them
  // notifies the editor. 440 Hz remains the default.
  component.selectTab(1);
  CHECK(component.getActiveTabIndex() == 1);
  const auto engineMin = component.getMinimumContentSize();
  const auto enginePref = component.getPreferredContentSize();
  component.setSize(engineMin.width, engineMin.height);
  checkLayoutAt(component, "motor minimo");
  component.setSize(enginePref.width, enginePref.height);
  checkLayoutAt(component, "motor preferido");
  CHECK(!component.getInfoLabelBounds().isEmpty());
  CHECK(component.getInfoLabelBounds().getBottom() <= enginePref.height);
  // 0.6.12: reference tuning field matches the combo boxes on both edges,
  // with the Hz suffix painted inside its right side.
  {
    const auto &pitchField = component.getReferencePitchEditor().getBounds();
    const auto &gridCombo = component.getDefaultGridComboBox().getBounds();
    const auto unit = component.getReferencePitchUnitBounds();
    CHECK(pitchField.getX() == gridCombo.getX());
    CHECK(pitchField.getRight() == gridCombo.getRight());
    CHECK(pitchField.getWidth() == gridCombo.getWidth());
    CHECK(pitchField.contains(unit));
    CHECK(unit.getRight() <= pitchField.getRight() - 8);
  }
  CHECK(component.getReferencePitchHz() >= 420 &&
        component.getReferencePitchHz() <= 450);
  CHECK(isValidTimelineGridDivisionValue(
      component.getDefaultGridDivision()));
  int seenPitch = 0;
  int seenGrid = 0;
  component.onReferencePitchChanged = [&](int hz) { seenPitch = hz; };
  component.onDefaultGridChanged = [&](int grid) { seenGrid = grid; };
  const int testPitch = initialPitch == 442 ? 443 : 442;
  const int testGrid = initialGrid == 8 ? 16 : 8;
  const TimelineGridDivision testTriplet =
      initialGrid == static_cast<int>(TimelineGridDivision::EighthTriplet)
          ? TimelineGridDivision::SixteenthTriplet
          : TimelineGridDivision::EighthTriplet;
  auto &pitchEditor = component.getReferencePitchEditor();
  CHECK(pitchEditor.isVisible());
  pitchEditor.setText(juce::String(testPitch), false);
  CHECK(component.commitReferencePitch());
  CHECK(seenPitch == testPitch);
  CHECK(component.getReferencePitchHz() == testPitch);
  CHECK(manager.getPitchReferenceHz() == testPitch);
  CHECK(pitchEditor.getText() == juce::String(testPitch));
  // Out-of-range input is rejected and restored, never clamped silently.
  pitchEditor.setText("400", false);
  CHECK(!component.commitReferencePitch());
  CHECK(component.getReferencePitchHz() == testPitch);
  CHECK(pitchEditor.getText() == juce::String(testPitch));
  pitchEditor.setText("451", false);
  CHECK(!component.commitReferencePitch());
  CHECK(component.getReferencePitchHz() == testPitch);
  const int secondPitch = testPitch == 448 ? 447 : 448;
  pitchEditor.setText(juce::String(secondPitch), false);
  CHECK(component.commitReferencePitch());
  CHECK(seenPitch == secondPitch);
  CHECK(manager.getPitchReferenceHz() == secondPitch);
  // 0.6.7: grid choices are interleaved by size: 1/1, 1/2, 1/2T, 1/4, ...
  {
    static const char *expectedOrder[] = {
        "1/1", "1/2", "1/2T", "1/4", "1/4T", "1/8",
        "1/8T", "1/16", "1/16T", "1/32", "1/32T"};
    auto &gridCombo = component.getDefaultGridComboBox();
    CHECK(gridCombo.getNumItems() == 11);
    for (int i = 0; i < 11; ++i)
      CHECK(gridCombo.getItemText(i) == expectedOrder[i]);
  }
  // 0.6.7: accent picker follows chromatic order while ids stay persisted.
  CHECK(accentHueForDisplaySlot(0) == 6); // grey
  CHECK(accentHueForDisplaySlot(1) == 5); // red
  CHECK(accentHueForDisplaySlot(2) == 1); // orange
  CHECK(accentHueForDisplaySlot(3) == 7); // gold
  CHECK(accentHueForDisplaySlot(4) == 4); // green
  CHECK(accentHueForDisplaySlot(5) == 0); // blue
  CHECK(accentHueForDisplaySlot(6) == 2); // violet
  CHECK(accentHueForDisplaySlot(7) == 3); // pink
  CHECK(accentSwatchColour(7).getRed() > 200 &&
        accentSwatchColour(7).getGreen() > 160 &&
        accentSwatchColour(7).getBlue() < 100);
  // 0.6.12: pink accent is a sakura rose, not magenta: green rises and the
  // blue-green difference stays moderate.
  {
    const auto pink = accentSwatchColour(3);
    CHECK(pink.getRed() > 210 && pink.getRed() > pink.getBlue());
    CHECK(pink.getGreen() > 120);
    CHECK(pink.getBlue() - pink.getGreen() < 50);
    CHECK(pink.getHue() > 0.92f);
  }
  // Default grid includes ternary subdivisions.
  component.getDefaultGridComboBox().setSelectedId(testGrid,
                                                    juce::sendNotificationSync);
  CHECK(seenGrid == testGrid);
  CHECK(manager.getDefaultGridDivision() == testGrid);
  component.getDefaultGridComboBox().setSelectedId(
      static_cast<int>(testTriplet), juce::sendNotificationSync);
  CHECK(seenGrid == static_cast<int>(testTriplet));
  CHECK(manager.getDefaultGridDivision() == static_cast<int>(testTriplet));
  CHECK(juce::String(timelineGridDivisionLabel(
            TimelineGridDivision::EighthTriplet)) == juce::String("1/8T"));
  CHECK(std::abs(timelineGridQuarterNotesFor(
                     TimelineGridDivision::EighthTriplet) -
                 1.0 / 3.0) < 1.0e-9);
  CHECK(std::abs(timelineGridQuarterNotesFor(
                     TimelineGridDivision::QuarterTriplet) -
                 2.0 / 3.0) < 1.0e-9);
  CHECK(std::abs(timelineGridQuarterNotesFor(
                     TimelineGridDivision::HalfTriplet) -
                 4.0 / 3.0) < 1.0e-9);
  CHECK(std::abs(timelineGridQuarterNotesFor(
                     TimelineGridDivision::SixteenthTriplet) -
                 1.0 / 6.0) < 1.0e-9);
  CHECK(std::abs(timelineGridQuarterNotesFor(
                     TimelineGridDivision::ThirtySecondTriplet) -
                 1.0 / 12.0) < 1.0e-9);
  // Restore the machine's persisted defaults.
  pitchEditor.setText(juce::String(initialPitch), false);
  CHECK(component.commitReferencePitch());
  component.getDefaultGridComboBox().setSelectedId(initialGrid,
                                                    juce::sendNotificationSync);
  CHECK(component.getReferencePitchHz() == initialPitch);
  CHECK(manager.getPitchReferenceHz() == initialPitch);
  CHECK(manager.getDefaultGridDivision() == initialGrid);
  // A repeated commit of the already stored value is a no-op and keeps it.
  seenPitch = 0;
  CHECK(component.commitReferencePitch());
  CHECK(seenPitch == 0);
  CHECK(component.getReferencePitchHz() == initialPitch);

  // Temas: six tabs, theme and accent hue applied to the global palette.
  component.selectTab(2);
  component.setSize(720, 440);
  checkLayoutAt(component, "temas");
  component.getAccentHueComboBox().setSelectedId(2, juce::sendNotificationSync);
  CHECK(component.getAccentHue() == 1);
  CHECK(currentAccentHue() == 1);
  component.getThemeModeComboBox().setSelectedId(2, juce::sendNotificationSync);
  CHECK(component.getThemeMode() == 1);
  CHECK(currentThemeMode() == 1);
  // 0.6.9: third neutral grey theme is persisted as mode 2.
  component.getThemeModeComboBox().setSelectedId(3, juce::sendNotificationSync);
  CHECK(component.getThemeMode() == 2);
  CHECK(currentThemeMode() == 2);
  CHECK(APP_COLOR_BACKGROUND.getRed() == 0x55);
  CHECK(APP_COLOR_BACKGROUND.getGreen() == 0x55);
  CHECK(APP_COLOR_BACKGROUND.getBlue() == 0x55);
  // 0.6.12: grey theme contrast: dark neutral buttons with light text, and a
  // light accent icon/marker on every hue so tools do not flip to black.
  {
    auto contrast = [](juce::Colour a, juce::Colour b) {
      auto lin = [](float c) {
        return c <= 0.04045f ? c / 12.92f
                             : std::pow((c + 0.055f) / 1.055f, 2.4f);
      };
      const float la = 0.2126f * lin(a.getFloatRed()) +
                       0.7152f * lin(a.getFloatGreen()) +
                       0.0722f * lin(a.getFloatBlue());
      const float lb = 0.2126f * lin(b.getFloatRed()) +
                       0.7152f * lin(b.getFloatGreen()) +
                       0.0722f * lin(b.getFloatBlue());
      return (juce::jmax(la, lb) + 0.05f) / (juce::jmin(la, lb) + 0.05f);
    };
    CHECK(contrast(APP_COLOR_BUTTON, APP_COLOR_SURFACE) >= 1.6f);
    CHECK(contrast(APP_COLOR_TEXT_PRIMARY, APP_COLOR_BUTTON) >= 7.0f);
    for (int hue = 0; hue < APP_ACCENT_COUNT; ++hue)
    {
      applyUiTheme(2, hue, 0, 0, 0);
      CHECK(currentThemeMode() == 2);
      CHECK(activeIconInkColour() == APP_COLOR_PRIMARY_GLOW);
      CHECK(contrast(activeIconInkColour(), APP_COLOR_RAIL_ACTIVE) >= 2.95f);
    }
    applyUiTheme(2, 1, 0, 0, 0);
    CHECK(currentAccentHue() == 1);
    const auto lifted = ensureReadableColour(
        juce::Colour(0xFF4E9BD6u), APP_COLOR_CANVAS_ROW_WHITE, 4.5f, true);
    CHECK(contrast(lifted, APP_COLOR_CANVAS_ROW_WHITE) >= 4.5f);
  }
  component.getThemeModeComboBox().setSelectedId(2, juce::sendNotificationSync);
  // 0.6.8: theme samples are 5:3 landscape rectangles (wider than tall), and
  // three grading faders are centred at zero and modify theme + accent live.
  for (int slot = 0; slot < APP_ACCENT_COUNT; ++slot)
  {
    const auto swatch = component.getThemeSwatchBounds(slot);
    CHECK(swatch.getWidth() > swatch.getHeight());
    CHECK(swatch.getWidth() * 3 == swatch.getHeight() * 5);
  }
  {
    auto &sat = component.getSaturationSlider();
    auto &con = component.getContrastSlider();
    auto &bri = component.getBrightnessSlider();
    CHECK(sat.getMinimum() == -100.0 && sat.getMaximum() == 100.0);
    CHECK(con.getMinimum() == -100.0 && con.getMaximum() == 100.0);
    CHECK(bri.getMinimum() == -100.0 && bri.getMaximum() == 100.0);
    CHECK(adjustThemeColour(juce::Colour(0xFF2E8FD6u), 0, 0, 0) ==
          juce::Colour(0xFF2E8FD6u));
    // 0.6.9: extremes stay readable instead of collapsing to black/white/grey.
    const auto brightMax = adjustThemeColour(juce::Colour(0xFF2E8FD6u), 0, 0, 100);
    const auto brightMin = adjustThemeColour(juce::Colour(0xFF2E8FD6u), 0, 0, -100);
    CHECK(brightMax != juce::Colours::white);
    CHECK(brightMin != juce::Colours::black);
    CHECK(brightMin.getRed() > 20 && brightMin.getBlue() > 100);
    const auto contrastMin =
        adjustThemeColour(juce::Colour(0xFF171717u), 0, -100, 0);
    const auto contrastMinPaper =
        adjustThemeColour(juce::Colour(0xFFE0E0E0u), 0, -100, 0);
    CHECK(contrastMin != juce::Colour(0xFF808080u));
    CHECK(contrastMinPaper.getBrightness() - contrastMin.getBrightness() > 0.45f);
    sat.setValue(-100.0, juce::sendNotificationSync);
    CHECK(component.getThemeSaturation() == -100);
    CHECK(manager.getThemeSaturation() == -100);
    CHECK(APP_COLOR_PRIMARY.getSaturation() < 0.01f);
    sat.setValue(0.0, juce::sendNotificationSync);
    CHECK(APP_COLOR_PRIMARY == accentSwatchColour(1));
    con.setValue(50.0, juce::sendNotificationSync);
    CHECK(component.getThemeContrast() == 50);
    CHECK(manager.getThemeContrast() == 50);
    con.setValue(0.0, juce::sendNotificationSync);
    bri.setValue(25.0, juce::sendNotificationSync);
    CHECK(component.getThemeBrightness() == 25);
    CHECK(manager.getThemeBrightness() == 25);
    bri.setValue(0.0, juce::sendNotificationSync);
    sat.setValue(initialSaturation, juce::sendNotificationSync);
    con.setValue(initialContrast, juce::sendNotificationSync);
    bri.setValue(initialBrightness, juce::sendNotificationSync);
  }
  // Restore the initial theme/accent for the rest of the checks.
  component.getThemeModeComboBox().setSelectedId(initialTheme + 1, juce::sendNotificationSync);
  component.getAccentHueComboBox().setSelectedId(initialHue + 1, juce::sendNotificationSync);

  // Debug: toggles live only here, not in General or Motor.
  component.selectTab(4);
  component.setSize(720, 440);
  checkLayoutAt(component, "depuracion");
  CHECK(!component.getInfoLabelBounds().isEmpty() == false);

  // About: version and lineage are shown; the longer copy must fit whole in
  // all six languages at both the preferred and minimum card sizes.
  component.selectTab(5);
  component.setSize(760, 520);
  checkLayoutAt(component, "acerca de");
  CHECK(component.getAboutText().containsIgnoreCase("HachiTune"));
  CHECK(component.getAboutText().containsIgnoreCase("PitchNet"));
  CHECK(component.getAboutText().containsIgnoreCase("Keinoaza"));
  CHECK(component.getAboutText().containsIgnoreCase("TuneX"));
  CHECK(component.getAboutText().containsIgnoreCase("AGPL-3.0"));
  {
    const auto savedLanguage =
        Localization::getInstance().getPersistedLanguageCode();
    for (const char *lang : {"es", "en", "ja", "ko", "zh", "zh-TW"})
    {
      component.applyLanguageSelection(lang);
      for (const auto size : {preferred, minimum})
      {
        component.setSize(size.width, size.height);
        component.selectTab(5);
        const auto area = component.getAboutTextBounds();
        CHECK(SettingsComponent::measureWrappedTextHeight(
                  component.getAboutText(), component.getAboutTextFont(),
                  area.getWidth()) <= area.getHeight());
      }
    }
    component.applyLanguageSelection(savedLanguage.isEmpty()
                                         ? "auto"
                                         : savedLanguage);
    component.setSize(preferred.width, preferred.height);
  }

  // Shortcuts: editable catalog with assign/clear/restore (no command manager
  // in this test -> rows still listed and buttons disabled).
  component.selectTab(3);
  component.setSize(800, 640);
  checkLayoutAt(component, "atajos");
  CHECK(component.getShortcutsComponent() != nullptr);
  CHECK(component.getShortcutsComponent()->getRowCount() >= 30);
  CHECK(component.getShortcutsComponent()->getShortcutTextForRow(0) == "...");

  // A size below the minimum is not a valid dialog size, but the layout must
  // still not throw or place the info card outside; the overlay is what clamps.
  component.selectTab(1);
  component.setSize(320, 240);
  const auto infoAtTiny = component.getInfoLabelBounds();
  CHECK(infoAtTiny.getBottom() <= component.getLocalBounds().getBottom());

  // 0.6.7 regression: reopening Ajustes on Temas with DirectML selected must
  // not leak the GPU device row into the Temas card.
  {
    const auto savedManagerDevice = manager.getDevice();
    manager.setDevice("DirectML");
    manager.saveConfig();
    component.selectTab(2);
    component.loadSettings();
    CHECK(!component.isGpuDeviceControlVisible());
    component.selectTab(1);
    CHECK(component.isGpuDeviceControlVisible());
    // Restore the widget to its initial availability-normalised device and
    // put the persisted manager config back exactly as it was.
    manager.setDevice(deviceBefore);
    manager.saveConfig();
    component.loadSettings();
    manager.setDevice(savedManagerDevice);
    manager.saveConfig();
  }

  // Back to General and its preferred size for the overlay checks.
  component.selectTab(0);
  component.setSize(preferred.width, preferred.height);
  CHECK(component.getSelectedDevice() == deviceBefore);
  CHECK(component.getGPUDeviceId() == gpuBefore);
  CHECK(component.getPitchDetectorType() == detectorBefore);

  // Overlay: below the minimum the content stays at its legible size inside a
  // viewport; above the preferred size it is capped at the preferred size.
  SettingsOverlay overlay(&manager, nullptr);
  overlay.setSize(360, 240);
  auto *content = overlay.getSettingsComponent();
  CHECK(content != nullptr);
  CHECK(content->getWidth() >= minimum.width);
  CHECK(content->getHeight() >= minimum.height);

  bool inViewport = false;
  for (auto *parent = content->getParentComponent(); parent != nullptr;
       parent = parent->getParentComponent())
    if (dynamic_cast<juce::Viewport *>(parent) != nullptr) {
      inViewport = true;
      break;
    }
  CHECK(inViewport);

  overlay.setSize(1200, 800);
  CHECK(content->getWidth() == preferred.width);
  CHECK(content->getHeight() == preferred.height);
  CHECK(overlay.getLocalBounds().contains(content->getBounds()));
  {
    const auto lastTab = content->getLastTabBounds();
    const auto tabCentre =
        overlay.getLocalPoint(content, lastTab.getCentre());
    const auto lastTabRight =
        overlay.getLocalPoint(content, lastTab.getTopRight()).x;
    const auto close = overlay.getCloseButtonBounds();
    CHECK(close.getCentreX() >= tabCentre.x);
    CHECK(close.getBottom() <= tabCentre.y - 10);
    // 0.6.12: the X right edge matches the About tab right edge.
    CHECK(close.getRight() == lastTabRight);
  }

  // Growing and shrinking again must not ratchet the content down.
  overlay.setSize(400, 300);
  CHECK(content->getWidth() >= minimum.width);
  CHECK(content->getHeight() >= minimum.height);
  overlay.setSize(1200, 800);
  CHECK(content->getWidth() == preferred.width);
  CHECK(content->getHeight() == preferred.height);

  if (argc > 1) {
    juce::File dir{juce::String(argv[1])};
    dir.createDirectory();
    auto capture = [&](juce::Component &c, const juce::String &name) {
      c.setVisible(true);
      juce::Image image = c.createComponentSnapshot(c.getLocalBounds(), true, 1.0f);
      std::printf("capture %s visible=%d size=%dx%d pixel=%08x\n",
                  name.toRawUTF8(), c.isVisible() ? 1 : 0, c.getWidth(),
                  c.getHeight(), image.getPixelAt(4, 4).getARGB());
      auto file = dir.getChildFile(name);
      file.deleteFile();
      juce::FileOutputStream out(file);
      juce::PNGImageFormat png;
      png.writeImageToStream(image, out);
    };
    component.setSize(minimum.width, minimum.height);
    capture(component, "settings-min.png");
    component.setSize(420, 320); // what the old overlay forced at small hosts
    capture(component, "settings-before-420x320.png");
    component.setSize(preferred.width, preferred.height);
    capture(component, "settings-preferred.png");
    overlay.setSize(360, 240);
    capture(overlay, "overlay-small.png");
    overlay.setSize(1200, 800);
    capture(overlay, "overlay-large.png");
  }

  std::printf("SettingsLayoutTests passed\n");
  return 0;
}



