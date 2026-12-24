#include "PianoKeysRenderer.h"
#include "PianoRollViewHelpers.h"
#include "../Components/AppFont.h"
#include "../../Utils/Core/Constants.h"
#include "../../Utils/UI/Theme.h"

void PianoKeysRenderer::draw(juce::Graphics &g,
                             int componentHeight,
                             int scrollBarSize,
                             ScaleMode manualScaleMode,
                             int manualScaleRootNote,
                             int estimatedTonicRootNote,
                             float pitchAxisOffsetSemitones)
{
  if (!coordMapper)
    return;

  const int pianoKeysWidth = CoordinateMapper::pianoKeysWidth;
  const int headerHeight = CoordinateMapper::headerHeight;

  auto keyArea = juce::Rectangle<int>(
      0, headerHeight, pianoKeysWidth,
      juce::jmax(0, componentHeight - headerHeight - scrollBarSize));

  juce::Graphics::ScopedSaveState savedState(g);
  g.reduceClipRegion(keyArea);

  // Background
  g.setColour(APP_COLOR_SURFACE_ALT);
  g.fillRect(keyArea);

  // 0.6.7: both the manual root and the estimated tonic follow the theme's
  // accent (0.4.1's fixed warm gold no longer overrides the chosen colour).
  const juce::Colour estimatedTonicColour = APP_COLOR_PRIMARY;
  const juce::Colour manualRootColour = APP_COLOR_PRIMARY;

  const float pixelsPerSemitone = coordMapper->getPixelsPerSemitone();
  // Use truncated scrollY to match grid origin (which uses static_cast<int>(scrollY))
  const int scrollYInt = static_cast<int>(coordMapper->getScrollY());

  for (int midi = MIN_MIDI_NOTE; midi <= MAX_MIDI_NOTE; ++midi)
  {
    float y = coordMapper->midiToY(
                  static_cast<float>(midi) + pitchAxisOffsetSemitones) -
              static_cast<float>(scrollYInt) + headerHeight;
    int noteInOctave = (midi % 12 + 12) % 12;

    const auto look = appearanceFor(noteInOctave, manualScaleMode,
                                    manualScaleRootNote,
                                    estimatedTonicRootNote);

    juce::Colour keyFill = pianoRollView::isBlackKey(noteInOctave)
                               ? APP_COLOR_PIANO_BLACK
                               : APP_COLOR_PIANO_WHITE;
    if (look.manualScaleVisible)
      keyFill = look.inManualScale ? keyFill.brighter(0.05f)
                                   : keyFill.darker(0.20f);
    if (look.isEstimatedTonic)
      keyFill = keyFill.interpolatedWith(estimatedTonicColour, 0.22f);

    g.setColour(keyFill);
    g.fillRect(0.0f, y, static_cast<float>(pianoKeysWidth),
               pixelsPerSemitone - 1);
    // A small black-key tongue on the left, so the strip reads as a keyboard
    // instead of a list of labels.
    if (pianoRollView::isBlackKey(noteInOctave))
    {
      g.setColour(APP_COLOR_BORDER_HIGHLIGHT);
      g.fillRect(0.0f, y + 1.0f, pianoKeysWidth * 0.62f,
                 juce::jmax(1.0f, pixelsPerSemitone - 2.0f));
    }
    g.setColour(APP_COLOR_BORDER_SUBTLE.withAlpha(0.9f));
    g.fillRect(0.0f, y + pixelsPerSemitone - 1.0f,
               static_cast<float>(pianoKeysWidth), 1.0f);

    // Scale/tonic marks sit on top of the key and its black-key tongue so they
    // are visible on every row and in every octave.
    const float markTop = y + 1.0f;
    const float markHeight = juce::jmax(1.0f, pixelsPerSemitone - 2.0f);
    if (look.isManualRoot)
    {
      g.setColour(manualRootColour);
      g.fillRect(0.0f, markTop, 2.0f, markHeight);
    }
    if (look.isEstimatedTonic)
    {
      // When the manual root is a different pitch class, both marks show side
      // by side; when they are the same, the gold tonic mark is enough.
      const float x = look.isManualRoot ? 2.0f : 0.0f;
      g.setColour(estimatedTonicColour);
      g.fillRect(x, markTop, 3.0f, markHeight);
    }

    // 0.4.3 (V1): the row text is decided by the same public rule the tests
    // measure (keyLabelForMidi), so the keyboard cannot drift from the model.
    juce::String noteName = keyLabelForMidi(midi, look);

    // C labels carry the octave; the rest stay unlabelled like Melodyne's
    // keyboard. 0.4.2 (V1.1): the marked tonic (manual root and/or detected
    // tonic) is named too, black keys included, so the reference is readable
    // on every visible octave. Manual root and estimate that differ stay two
    // distinct labels because they are two distinct pitch classes.
    if (!keyLabelVisible(noteInOctave == 0, look))
      noteName.clear();

    juce::Colour textColour = pianoRollView::isBlackKey(noteInOctave)
                                  ? APP_COLOR_PIANO_TEXT
                                  : APP_COLOR_PIANO_TEXT_DIM;
    if (look.manualScaleVisible && !look.inManualScale)
      textColour = textColour.withMultipliedAlpha(0.72f);
    g.setColour(textColour);
    g.setFont(AppFont::getBoldFont(10.5f));
    g.drawText(noteName, 0, static_cast<int>(y), pianoKeysWidth,
               static_cast<int>(pixelsPerSemitone),
               juce::Justification::centred);
  }
}
