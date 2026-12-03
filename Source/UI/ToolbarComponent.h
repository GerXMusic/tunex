#pragma once

#include "../JuceHeader.h"
#include "../Utils/Core/Constants.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/UI/Theme.h"
#include "Buttons.h"
#include "../Models/Project.h"
#include "GuiTypes.h"
#include "MelodyneIcons.h"
#include "Components/ToolIconStrip.h"
#include <optional>
#include <array>

// Forward declaration - EditMode is defined in PianoRollComponent.h
enum class EditMode;

// Tool button with hover and active states
class ToolButton : public juce::DrawableButton
{
public:
    ToolButton(const juce::String &name) : juce::DrawableButton(name, juce::DrawableButton::ImageFitted) {}

    void setActive(bool active)
    {
        isActive = active;
        repaint();
    }
    bool getActive() const { return isActive; }

    void paint(juce::Graphics &g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(2.0f);
        auto corner = 6.0f;

        if (isActive)
        {
            // Solid primary fill with subtle inner brightness
            g.setColour(APP_COLOR_PRIMARY.withAlpha(0.85f));
            g.fillRoundedRectangle(bounds, corner);

            // Soft inner highlight along top edge
            g.setColour(juce::Colour(0x18FFFFFFu));
            g.fillRoundedRectangle(bounds.removeFromTop(bounds.getHeight() * 0.45f), corner);
        }
        else if (isMouseOver())
        {
            g.setColour(APP_COLOR_SURFACE_RAISED.brighter(0.06f));
            g.fillRoundedRectangle(bounds, corner);
            g.setColour(APP_COLOR_BORDER.withAlpha(0.5f));
            g.drawRoundedRectangle(bounds, corner, 0.75f);
        }

        juce::DrawableButton::paint(g);
    }

private:
    bool isActive = false;
};

class ToolbarComponent : public juce::Component,
                         public juce::Button::Listener,
                         public juce::Slider::Listener
{
public:
    ToolbarComponent();
    ~ToolbarComponent() override;

    void paint(juce::Graphics &g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent &e) override;
    void mouseDrag(const juce::MouseEvent &e) override;
    void mouseDoubleClick(const juce::MouseEvent &e) override;

    void buttonClicked(juce::Button *button) override;

    /** Re-applies every tooltip and caption after a language change. */
    void refreshLocalisedText();
    void sliderValueChanged(juce::Slider *slider) override;

    void setPlaying(bool playing);
    void setTransportEnabled(bool enabled);
    // False when the plugin cannot drive the host transport (non-ARA plugin
    // mode): play / stop / cycle stay disabled, only capture remains usable.
    void setHostTransportAvailable(bool available);
    bool isHostTransportAvailable() const { return hostTransportAvailable; }
    void setToolGroupEnabled(bool enabled);
    void setCurrentTime(double time);
    void setTotalTime(double time);
    void setEditMode(EditMode mode);
    void setZoom(float pixelsPerSecond); // Update zoom slider without triggering callback
    void setLoopEnabled(bool enabled);
    void setAuditionEnabled(bool enabled);
    void setParametersVisible(bool visible);
    void setLeftPanelVisible(bool visible);
    // Left-panel group is ARA only; hidden (and takes no space) otherwise.
    void setLeftPanelAvailable(bool available);
    void setUndoRedoEnabled(bool undoEnabled, bool redoEnabled);
    bool isFollowPlayback() const { return followPlayback; }
    bool isLoopEnabled() const { return loopEnabled; }

    // ── Melodyne/SynthV editor chrome ──────────────────────────────
    void setUiMode(EditorUiMode mode);
    EditorUiMode getUiMode() const { return uiMode; }
    void setScaleSummary(const juce::String& root, const juce::String& mode);
    void setTempoSummary(const juce::String& text);
    void setGridSummary(const juce::String& text);
    void setEngineSummary(const juce::String& text);
    void setActiveTool(EditorTool tool);
    EditorTool getActiveTool() const { return activeTool; }

    // 0.3.2 (V2): the same six-group catalog as the floating menu. The group
    // row carries the six groups; a second icon row under it shows the
    // hovered group's entries (primary tool first, then its variants). Both
    // rows use the shared ToolIconStrip, so hover and click are resolved on
    // the icons and the pointer can travel down without the row closing.
    juce::Rectangle<int> getToolButtonBounds(int groupIndex) const;
    bool toolGroupHasSubmenu(int groupIndex) const;
    juce::StringArray getToolGroupSubmenuLabels(int groupIndex) const;
    /** Opens (and keeps open) the variant row of a group. */
    void showToolGroupSubmenu(int groupIndex);
    /** Shared selection path used by the button, the submenu and the tests. */
    void activateTool(EditorTool tool);
    bool isToolButtonEnabled(int groupIndex) const;
    bool isToolGroupVisible(int groupIndex) const;
    bool isToolGroupActive(int groupIndex) const;

    // Variant row (second line of the same tool strip).
    int getOpenVariantGroup() const { return openVariantGroup; }
    int getVariantToolCount() const;
    EditorTool getVariantToolAt(int index) const;
    juce::Rectangle<int> getVariantButtonBounds(int index) const;
    juce::String getToolTooltipAt(int index) const;
    /** Test hooks: hover and a real click on either row. */
    bool hoverToolGroup(int groupIndex);
    bool clickToolGroup(int groupIndex);
    bool clickVariant(int index);

    // Plugin mode
    void setPluginMode(bool isPlugin);
    void setRecordControlVisible(bool visible);
    void setRecordArmed(bool armed);
    // Tarea 2 (2026-11-22): bypass del documento (D-260) en la barra superior,
    // a la derecha del grupo de escala/tiempo/rejilla. Icono tipo Melodyne.
    void setBypassState(bool active);
    bool isBypassActive() const { return bypassActive; }
    bool isBypassButtonVisible() const { return bypassButton.isVisible(); }
    // Camino sincrono del onClick (tests y canal de control).
    void clickBypassNow() { if (bypassButton.onClick) bypassButton.onClick(); }
    juce::Rectangle<int> getBypassButtonBounds() const { return bypassButton.getBounds(); }
    juce::Rectangle<int> getGridButtonBounds() const { return gridButton.getBounds(); }
    std::function<void()> onBypassClicked;

    // Icono del bypass (estilo Melodyne): caja con la flecha que la atraviesa.
    class BypassIconButton final : public juce::Button
    {
    public:
        BypassIconButton() : juce::Button("Bypass") {}
        void paintButton(juce::Graphics& g, bool over, bool down) override;
    };
    // Progress bar control
    void showProgress(const juce::String &message);
    void hideProgress();
    void setProgress(float progress); // 0.0 to 1.0, or -1 for indeterminate

    void setStatusMessage(const juce::String &message);

    std::function<void()> onPlay;
    std::function<void()> onPause;
    std::function<void()> onStop;
    std::function<void(float)> onZoomChanged;
    std::function<void(EditMode)> onEditModeChanged;
    std::function<void(bool)> onToggleLoop;
    std::function<void()> onUndo;
    std::function<void()> onRedo;
    std::function<void(bool)> onToggleRecord;
    std::function<void(bool)> onToggleAudition;

    std::function<void(bool)> onToggleParameters; // Called with new visibility state
    std::function<void(bool)> onToggleLeftPanel;  // Called with new left-panel visibility
    std::function<void(EditorUiMode)> onUiModeChanged;
    std::function<void(EditorTool)> onToolSelected;
    std::function<void(int)> onScaleRootSelected;
    std::function<void(int)> onScaleModeSelected;
    // Editor scale switches, now part of the top scale dropdown.
    std::function<bool()> isProjectKeyUsed;
    std::function<void(bool)> onProjectKeyUsedChanged;
    std::function<bool()> isSnapToScale;
    std::function<void(bool)> onSnapToScaleChanged;
    std::function<void(int)> onGridDivisionSelected;
    std::function<void()> onEngineClicked;
    // Clip / Track view toggle (ARA only). Hidden until made available.
    void setTrackViewAvailable(bool available);
    void setTrackViewMode(bool track);
    std::function<void(bool)> onTrackViewModeChanged; // true = Track mode
    // Note: Removed onRender - Melodyne-style: edits automatically trigger real-time processing

private:
    void updateTimeDisplay();
    juce::String formatTime(double seconds);

    ToggleButton recordButton;
    ToggleButton playButton;
    Button stopButton;
    ToggleButton loopButton;
    juce::Image logoImage;

    bool pluginMode = false;
    bool hostTransportAvailable = true;
    bool transportEnabled = false;
    // Note: Removed renderButton - Melodyne-style: automatic real-time processing

    // Edit mode buttons
    ToggleButton selectModeButton;
    ToggleButton splitModeButton;
    ToggleButton pitchDrawingModeButton;
    ToggleButton timingModeButton;
    ToggleButton followButton;
    ToggleButton auditionButton;
    Button undoButton;
    Button redoButton;
    ToggleButton parametersButton;
    ToggleButton leftPanelButton; // sits in its own group between logo and transport
    bool leftPanelAvailable = false;
    ToggleButton trackViewButton;
    bool trackViewAvailable = false;
    void refreshTrackViewTooltip();

    // Melodyne/SynthV chrome.
    toolIconStrip::Strip toolGroupStrip;
    toolIconStrip::Strip toolVariantStrip;
    int openVariantGroup = -1;
    void refreshVariantRow();
    void hoverGroupAt(int groupIndex);
    juce::TextButton basicModeButton { "Basic" };
    juce::TextButton advancedModeButton { "Advanced" };
    juce::TextButton scaleButton;
    juce::TextButton tempoButton;
    juce::TextButton gridButton;
    BypassIconButton bypassButton;
    bool bypassActive = false;
    juce::TextButton engineButton;
    EditorUiMode uiMode = EditorUiMode::Basic;
    EditorTool activeTool = EditorTool::Main;
    juce::String scaleRootLabel { "C" };
    juce::String scaleModeLabel { "Major" };
    juce::String tempoLabelText { "120.00" };
    juce::String gridLabelText { "1/4" };
    juce::String engineLabelText { "Classic" };
    juce::Rectangle<int> basicModeBounds;
    juce::Rectangle<int> advancedModeBounds;
    juce::Rectangle<int> rightGroupBounds;
    void showScaleMenu();
    void showGridMenu();
    void updateModeButtonStates();
    void updateToolButtonStates();
    juce::Rectangle<int> toolContainerBounds;    // For drawing container background
    juce::Rectangle<int> transportCapsuleBounds; // For drawing transport capsule background
    juce::Rectangle<int> leftPanelCapsuleBounds; // For drawing the left-panel group background
    juce::Rectangle<int> timeCapsuleBounds;      // For drawing centered time capsule

    juce::Label timeLabel;

    juce::Slider zoomSlider;
    juce::Label zoomLabel;

    // Progress components
    double progressValue = 0.0; // Must be declared before progressBar
    juce::ProgressBar progressBar{progressValue};
    juce::Label progressLabel;
    bool showingProgress = false;

    bool parametersVisible = false;

    double currentTime = 0.0;
    double totalTime = 0.0;
    bool isPlaying = false;
    bool followPlayback = true;
    bool loopEnabled = false;
    int currentEditModeInt = 0;

#if JUCE_MAC
    juce::ComponentDragger dragger;
#endif

    // Declared last so it is torn down before the widgets it refreshes.
    LocalisationWatcher languageWatcher{[this]
                                        {
                                            refreshLocalisedText();
                                            resized();
                                            repaint();
                                        }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ToolbarComponent)
};
