// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "MidiGuideSourceStyle.h"

#include <cstdint>
#include <vector>

namespace midiGuideSource
{
namespace
{
// D-401 §5: eight fixed colours, in index order.
const char *const kPalette[] = {"#4E9BD6", "#E0A33A", "#7BC47F", "#C77DD8",
                                "#E06C75", "#56C2C9", "#B8B45A", "#9A9A9A"};
constexpr int kPaletteSize = 8;

// Lowercase tokens split on everything that is not [a-z0-9].
std::vector<juce::String> tokensOf(const juce::String &text)
{
    const auto lower = text.toLowerCase();
    std::vector<juce::String> tokens;
    juce::String current;
    for (int i = 0; i < lower.length(); ++i)
    {
        const auto c = lower[i];
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (alnum)
        {
            current << c;
            continue;
        }
        if (current.isNotEmpty())
            tokens.push_back(current);
        current.clear();
    }
    if (current.isNotEmpty())
        tokens.push_back(current);
    return tokens;
}

bool isHarmonyToken(const juce::String &token)
{
    if (token == "harm" || token == "harmony" || token == "coro")
        return true;
    // harm1 .. harmN (D-401 §4) and the Spanish names of the real project:
    // armonia / armonia1 / harmonia / harmonia2 (D-405 §6).
    static const char *const kStems[] = {"harm", "armonia", "harmonia"};
    for (const auto *stem : kStems)
    {
        const juce::String prefix(stem);
        if (token == prefix)
            return true;
        if (!token.startsWith(prefix) || token.length() <= prefix.length())
            continue;
        bool digits = true;
        for (int i = prefix.length(); i < token.length(); ++i)
            if (token[i] < '0' || token[i] > '9')
                digits = false;
        if (digits)
            return true;
    }
    return false;
}

bool hasToken(const std::vector<juce::String> &tokens,
              std::initializer_list<const char *> names)
{
    for (const auto &token : tokens)
        for (const auto *name : names)
            if (token == name)
                return true;
    return false;
}

juce::uint32 fnv1a32(const juce::String &text)
{
    juce::uint32 hash = 2166136261u;
    const auto utf8 = text.toUTF8();
    if (const char *p = utf8.getAddress())
        for (; *p != '\0'; ++p)
        {
            hash ^= static_cast<juce::uint32>(
                static_cast<unsigned char>(*p));
            hash *= 16777619u;
        }
    return hash;
}

// `reaper:<trackGUID>` of the id, for the R10 three-field shape and for the
// V7 two-field one; empty otherwise.
juce::String trackIdentityOfSourceId(const juce::String &sourceId)
{
    if (!sourceId.startsWith("reaper:"))
        return {};
    const int second = sourceId.indexOfChar(7, ':'); // after "reaper:"
    if (second < 0)
    {
        // V7/D-406: `reaper:<GUID>` is already the track and the whole id.
        return sourceId.length() > 7 ? sourceId.trim() : juce::String();
    }
    if (second <= 7)
        return {};
    return sourceId.substring(0, second);
}
} // namespace

midiGuideSource::SourceOrigin
midiGuideSource::originOf(const GuideSource &guide)
{
    const juce::String kind(guide.kind);
    const juce::String id(guide.id);
    // `kind` survives the sidecar; the id prefix is what a live JSON carries
    // even when an old writer left `kind` empty.
    if (kind == "companion" || id.startsWith("companion:"))
        return SourceOrigin::companion;
    if (kind == "reascript" || id.startsWith("reaper:"))
        return SourceOrigin::reaper;
    return SourceOrigin::file;
}

int midiGuideSource::precedenceRank(const GuideSource &guide)
{
    return static_cast<int>(originOf(guide));
}

juce::String midiGuideSource::originName(SourceOrigin origin)
{
    switch (origin)
    {
    case SourceOrigin::companion:
        return "companion";
    case SourceOrigin::reaper:
        return "reaper";
    case SourceOrigin::file:
        break;
    }
    return "file";
}
juce::StringArray palette()
{
    juce::StringArray colours;
    for (int i = 0; i < kPaletteSize; ++i)
        colours.add(kPalette[i]);
    return colours;
}

juce::String roleForName(const juce::String &sourceName)
{
    const auto tokens = tokensOf(sourceName);
    if (tokens.empty())
        return "otra";

    // Precedence (D-401 §4): lead > harmony > double > adlib > otra.
    // D-405 §6: `principal` is the Spanish name of the lead.
    if (hasToken(tokens, {"lead", "principal"}))
        return "lead";
    for (const auto &token : tokens)
        if (isHarmonyToken(token))
            return "harmony";
    if (hasToken(tokens, {"double", "dbl", "doubler"}))
        return "double";
    for (const auto &token : tokens)
        if (token == "adlib")
            return "adlib";
    // "ad-lib" splits into "ad" + "lib"; the compact form is adlib (D-401).
    const auto compact = sourceName.toLowerCase().retainCharacters(
        "abcdefghijklmnopqrstuvwxyz0123456789");
    if (compact.contains("adlib"))
        return "adlib";
    return "otra";
}

juce::String roleFor(const GuideSource &guide)
{
    const juce::String trackName(guide.trackName);
    return roleForName(trackName.isNotEmpty() ? trackName
                                              : juce::String(guide.label));
}

juce::String trackKeyFor(const GuideSource &guide)
{
    // D-405 §2: the same shape and the same normalisation as the host key
    // (TrackIdentity trims), or a trailing space in the host's track name would
    // send its own live guide to a different bucket.
    const juce::String trackName = juce::String(guide.trackName).trim();
    if (trackName.isEmpty())
        return {};
    return "name:" + trackName;
}

juce::String identityFor(const GuideSource &guide)
{
    const auto key = trackKeyFor(guide);
    if (key.isNotEmpty())
        return key;
    auto identity = trackIdentityOfSourceId(juce::String(guide.id));
    if (identity.isNotEmpty())
        return identity;
    const juce::String label(guide.label);
    return label.isNotEmpty() ? label : juce::String(guide.id);
}

juce::String colourForRank(int rank)
{
    const auto index = rank % kPaletteSize;
    return kPalette[index < 0 ? index + kPaletteSize : index];
}

juce::String colourForRow(bool useDawTrackColour, const juce::String &dawColour,
                          const juce::String &localColour)
{
    if (!useDawTrackColour)
        return localColour;
    auto daw = dawColour.trim();
    if (daw.isEmpty())
        return localColour;
    if (!daw.startsWithChar('#'))
        daw = "#" + daw;
    return daw;
}

juce::String colourForSourceId(const juce::String &sourceId,
                               const juce::String &fallbackName)
{
    auto identity = trackIdentityOfSourceId(sourceId);
    if (identity.isEmpty())
        identity = fallbackName.isNotEmpty() ? fallbackName : sourceId;
    return colourForRank(static_cast<int>(
        fnv1a32(identity) % static_cast<juce::uint32>(kPaletteSize)));
}
} // namespace midiGuideSource
