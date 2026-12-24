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
        auto corner = APP_BUTTON_CORNER_RADIUS;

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
                         public juce::Slider::Listener,
                         private juce::Timer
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
    /** Recreates the accent-tinted logo and control colours for the theme. */
    void refreshTheme();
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

    // 0.3.2 (V2): the same six-group catalog as the floating menu. The top
    // bar is one row of group icons; hovering a group with variants drops a
    // vertical submenu column attached under that icon, inside the same tool
    // block (Melodyne's shape). Both use the shared ToolIconStrip, so hover
    // and click are resolved on the icons and the pointer can travel down
    // without the submenu closing.
    juce::Rectangle<int> getToolButtonBounds(int groupIndex) const;
    bool toolGroupHasSubmenu(int groupIndex) const;
    juce::StringArray getToolGroupSubmenuLabels(int groupIndex) const;
    /** Opens the submenu of a group under its icon. */
    void showToolGroupSubmenu(int groupIndex);
    /** Shared selection path used by the button, the submenu and the tests. */
    void activateTool(EditorTool tool);
    bool isToolButtonEnabled(int groupIndex) const;
    bool isToolGroupVisible(int groupIndex) const;
    bool isToolGroupActive(int groupIndex) const;
    /** The tool currently drawn on that group's icon (active sub-tool). */
    EditorTool getDisplayedToolForGroup(int groupIndex) const;

    // Submenu column under the hovered group icon.
    int getOpenSubmenuGroup() const { return openSubmenuGroup; }
    bool isSubmenuVisible() const;
    int getSubmenuToolCount() const;
    EditorTool getSubmenuToolAt(int index) const;
    juce::Rectangle<int> getSubmenuButtonBounds(int index) const;
    juce::Rectangle<int> getSubmenuBounds() const;
    juce::String getSubmenuTooltipAt(int index) const;
    /** Test hooks: hover and a real click on the row or the submenu. */
    bool hoverToolGroup(int groupIndex);
    bool clickToolGroup(int groupIndex);
    bool clickSubmenu(int index);
    void hideSubmenuForTest() { hideSubmenu(); }

    // Melodyne-style drop-down: the tool block grows a column under the icon.
    class SubmenuOverlay final : public juce::Component
    {
    public:
        SubmenuOverlay();
        void paint(juce::Graphics &g) override;
        void resized() override;
        toolIconStrip::Strip strip;
    };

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
    /// A1 (D-410): render in progress with the colour of the engine that pass
    /// will use. Load/save/export keep `showProgress` (the default colour).
    void showRenderProgress(const juce::String &message,
                            SynthesisEngineType engine);
    void hideProgress();
    void setProgress(float progress); // 0.0 to 1.0, or -1 for indeterminate
    /// Colour currently on the progress bar (tests and control channel).
    juce::Colour getProgressBarColour() const;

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
    void updateThemedLogo();

    ToggleButton recordButton;
    ToggleButton playButton;
    Button stopButton;
    ToggleButton loopButton;
    juce::Image logoImage;
    juce::Image themedLogo;
    int themedLogoMode = -1;
    int themedLogoHue = -1;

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
    std::unique_ptr<SubmenuOverlay> submenuOverlay;
    int openSubmenuGroup = -1;
    void refreshSubmenu();
    void timerCallback() override;
    void hoverGroupAt(int groupIndex);
    void hideSubmenu();
    void positionSubmenu();
    void attachSubmenu();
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
    // A1 (D-410): true while the bar carries a render's engine colour, so the
    // per-step `showProgress` messages do not reset it and `hideProgress`
    // restores the default colour when the pass closes (success or failure).
    bool renderColourActive = false;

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
