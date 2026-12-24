// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "MidiGuideJson.h"

namespace midiGuideJson
{
// 17 significant digits round-trip every finite double, and the JSON parser
// JUCE uses (`readDoubleValue`, 17+1 digits) reads them back exactly. Same
// number of digits as ProjectSerializer's own precision budget, so a guide
// written here and one written by the host archive agree bit for bit.
juce::String number(double value) { return juce::String(value, 17); }

juce::String quoted(const juce::String& text)
{
    return juce::JSON::toString(juce::var(text), true);
}

bool notesAreFinite(const GuideSource& guide)
{
    for (const auto& note : guide.notes)
        if (!juce::juce_isfinite(note.startQuarter) ||
            !juce::juce_isfinite(note.endQuarter) ||
            !juce::juce_isfinite(static_cast<double>(note.pitch)) ||
            !juce::juce_isfinite(static_cast<double>(note.velocity)))
            return false;
    return true;
}

juce::String guideEntry(const GuideSource& guide,
                        const juce::String& ownerTrackKey,
                        const juce::String& origin)
{
    juce::String out;
    out << "    {\n";
    out << "      \"id\": " << quoted(juce::String(guide.id)) << ",\n";
    out << "      \"label\": " << quoted(juce::String(guide.label)) << ",\n";
    if (!guide.displayAlias.empty())
        out << "      \"displayAlias\": "
            << quoted(juce::String(guide.displayAlias)) << ",\n";
    out << "      \"kind\": " << quoted(juce::String(guide.kind)) << ",\n";
    out << "      \"importedAt\": " << quoted(juce::String(guide.importedAt))
        << ",\n";
    // V2/D-401: additive entry fields. Old files have neither, and the reader
    // defaults to "" (role from the label) and visible=true.
    out << "      \"trackName\": " << quoted(juce::String(guide.trackName))
        << ",\n";
    out << "      \"visible\": " << (guide.visible ? "true" : "false")
        << ",\n";
    // V9/D-411: only the document state needs them (one list for every track);
    // a sidecar passes them empty and its bytes are unchanged.
    if (ownerTrackKey.isNotEmpty())
        out << "      \"trackKey\": " << quoted(ownerTrackKey) << ",\n";
    if (origin.isNotEmpty())
        out << "      \"origin\": " << quoted(origin) << ",\n";
    // V8/D-409-D-410: additive entry fields. Old sidecars have none, and the
    // reader defaults to "" / 0 (an unknown project and an unknown ordinal).
    out << "      \"projectId\": " << quoted(juce::String(guide.projectId))
        << ",\n";
    out << "      \"projectName\": " << quoted(juce::String(guide.projectName))
        << ",\n";
    out << "      \"trackOrdinal\": " << guide.trackOrdinal << ",\n";
    out << "      \"notes\": [";
    for (std::size_t i = 0; i < guide.notes.size(); ++i)
    {
        const auto& note = guide.notes[i];
        out << (i == 0 ? "\n" : ",\n");
        out << "        [" << number(note.startQuarter) << ", "
            << number(note.endQuarter) << ", "
            << number(static_cast<double>(note.pitch)) << ", "
            << number(static_cast<double>(note.velocity)) << "]";
    }
    if (!guide.notes.empty())
        out << "\n      ";
    out << "]\n";
    out << "    }";
    return out;
}

bool parseGuideEntry(const juce::var& entryVar, GuideSource& guide,
                     juce::String& ownerTrackKey, juce::String& origin,
                     juce::String& why)
{
    ownerTrackKey.clear();
    origin.clear();
    if (!entryVar.isObject())
    {
        why = "guide is not an object";
        return false;
    }
    auto* guideObj = entryVar.getDynamicObject();
    if (guideObj == nullptr)
    {
        why = "guide is not an object";
        return false;
    }

    guide.id = guideObj->getProperty("id").toString().toStdString();
    guide.label = guideObj->getProperty("label").toString().toStdString();
    guide.displayAlias =
        guideObj->getProperty("displayAlias").toString().toStdString();
    guide.kind = guideObj->getProperty("kind").toString().toStdString();
    guide.importedAt =
        guideObj->getProperty("importedAt").toString().toStdString();
    // V2/D-401: additive; absent in older sidecars (visible defaults true).
    guide.trackName =
        guideObj->getProperty("trackName").toString().toStdString();
    // V9/D-411: additive; absent in sidecars and in archives written before it.
    ownerTrackKey = guideObj->getProperty("trackKey").toString();
    origin = guideObj->getProperty("origin").toString();
    // V8/D-409-D-410: additive; absent in older sidecars ("" / 0).
    guide.projectId =
        guideObj->getProperty("projectId").toString().toStdString();
    guide.projectName =
        guideObj->getProperty("projectName").toString().toStdString();
    guide.trackOrdinal =
        static_cast<int>(guideObj->getProperty("trackOrdinal"));
    const auto visibleVar = guideObj->getProperty("visible");
    guide.visible = visibleVar.isVoid() ? true : static_cast<bool>(visibleVar);
    if (guide.id.empty())
    {
        why = "guide without id";
        return false;
    }

    auto* notes = guideObj->getProperty("notes").getArray();
    if (notes == nullptr)
    {
        why = "guide without notes";
        return false;
    }

    guide.notes.clear();
    guide.notes.reserve(static_cast<std::size_t>(notes->size()));
    for (const auto& entry : *notes)
    {
        auto* values = entry.getArray();
        if (values == nullptr || values->size() < 3)
        {
            why = "malformed note";
            return false;
        }
        GuideNote note;
        note.startQuarter = static_cast<double>((*values)[0]);
        note.endQuarter = static_cast<double>((*values)[1]);
        note.pitch =
            static_cast<float>(static_cast<double>((*values)[2]));
        note.velocity =
            values->size() > 3
                ? static_cast<float>(static_cast<double>((*values)[3]))
                : 0.0f;
        if (!juce::juce_isfinite(note.startQuarter) ||
            !juce::juce_isfinite(note.endQuarter) ||
            !juce::juce_isfinite(static_cast<double>(note.pitch)))
        {
            why = "non-finite note";
            return false;
        }
        guide.notes.push_back(note);
    }
    return true;
}
} // namespace midiGuideJson
