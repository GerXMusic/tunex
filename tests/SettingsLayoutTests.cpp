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
    if (!isChrome)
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
  const bool initialNotation = component.getNotationSolfege();

  const auto minimum = component.getMinimumContentSize();
  const auto preferred = component.getPreferredContentSize();
  CHECK(minimum.width >= 600);
  CHECK(minimum.height >= 480);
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
  // Restore the initial theme/accent for the rest of the checks.
  component.getThemeModeComboBox().setSelectedId(initialTheme + 1, juce::sendNotificationSync);
  component.getAccentHueComboBox().setSelectedId(initialHue + 1, juce::sendNotificationSync);

  // Debug: toggles live only here, not in General or Motor.
  component.selectTab(4);
  component.setSize(720, 440);
  checkLayoutAt(component, "depuracion");
  CHECK(!component.getInfoLabelBounds().isEmpty() == false);

  // About: version and lineage are shown.
  component.selectTab(5);
  component.setSize(760, 520);
  checkLayoutAt(component, "acerca de");
  CHECK(component.getAboutText().containsIgnoreCase("HachiTune"));
  CHECK(component.getAboutText().containsIgnoreCase("PitchNet"));
  CHECK(component.getAboutText().containsIgnoreCase("Keinoaza"));
  CHECK(component.getAboutText().containsIgnoreCase("TuneX"));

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



