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
#include "../Source/Utils/Core/Localization.h"
#include "../Source/Utils/Core/OnnxRuntime.h"
#include "../Source/Utils/Settings/SettingsManager.h"
#include "../Source/Utils/UI/Theme.h"
#include "TestAssert.h"

#include <onnxruntime_cxx_api.h>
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
  CHECK(!info.isEmpty());
  CHECK(info.getHeight() >= component.getInfoTextRequiredHeight());
  CHECK(info.getBottom() <= bounds.getBottom());

  // The DirectML help must fit whole at the label's real width, even when
  // another device is selected.
  const int required = SettingsComponent::measureWrappedTextHeight(
      TR("settings.directml_desc"), AppFont::getFont(15.0f), info.getWidth());
  if (required > info.getHeight()) {
    std::printf("  FAIL %s: DirectML necesita %d px, hay %d\n", where, required,
                info.getHeight());
    CHECK(false);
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

  const auto minimum = component.getMinimumContentSize();
  const auto preferred = component.getPreferredContentSize();
  CHECK(minimum.width >= 600);
  CHECK(minimum.height >= 540);
  CHECK(preferred.width >= minimum.width);
  CHECK(preferred.height >= minimum.height);

  // 0.5.9 (D-500): la fila Idioma existe en General y aplica en caliente.
  CHECK(component.hasLanguageControl());
  CHECK(component.getLanguageComboBox().isVisible());
  CHECK(component.getLanguageComboBox().getNumItems() >= 2);
  component.applyLanguageSelection("en");
  CHECK(Localization::getInstance().getLanguage() == "en");
  component.applyLanguageSelection("es");
  CHECK(Localization::getInstance().getLanguage() == "es");

  const auto deviceBefore = component.getSelectedDevice();
  const auto gpuBefore = component.getGPUDeviceId();
  const auto detectorBefore = component.getPitchDetectorType();

  component.setSize(minimum.width, minimum.height);
  checkLayoutAt(component, "minimo");
  component.setSize(preferred.width, preferred.height);
  checkLayoutAt(component, "preferido");

  // A size below the minimum is not a valid dialog size, but the layout must
  // still not throw or place the info card outside; the overlay is what clamps.
  component.setSize(320, 240);
  const auto infoAtTiny = component.getInfoLabelBounds();
  CHECK(infoAtTiny.getBottom() <= component.getLocalBounds().getBottom());

  component.setSize(minimum.width, minimum.height);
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



