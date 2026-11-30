// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "MidiGuideDocumentState.h"

#include "MidiGuideJson.h"

namespace midiGuideDocument
{
juce::String serialize(const State& state)
{
    juce::String json;
    json << "{\n";
    json << "  \"format\": " << kFormatVersion << ",\n";
    json << "  \"scope\": \"document\",\n";
    json << "  \"projectId\": " << midiGuideJson::quoted(state.projectId)
         << ",\n";
    json << "  \"guides\": [";
    for (std::size_t i = 0; i < state.records.size(); ++i)
    {
        const auto& record = state.records[i];
        json << (i == 0 ? "\n" : ",\n");
        json << midiGuideJson::guideEntry(record.guide, record.trackKey,
                                          record.origin);
    }
    if (!state.records.empty())
        json << "\n  ";
    json << "]\n}\n";
    return json;
}

bool parse(const juce::String& text, State& state, juce::String& why)
{
    state = State{};
    juce::var rootVar;
    if (juce::JSON::parse(text, rootVar).failed() || !rootVar.isObject())
    {
        why = "not valid JSON";
        return false;
    }
    auto* root = rootVar.getDynamicObject();
    if (root == nullptr)
    {
        why = "not an object";
        return false;
    }
    const auto format = static_cast<int>(root->getProperty("format"));
    if (format != kFormatVersion)
    {
        why = "format " + juce::String(format);
        return false;
    }
    if (root->getProperty("scope").toString() != "document")
    {
        why = "not the document state";
        return false;
    }
    auto* guides = root->getProperty("guides").getArray();
    if (guides == nullptr)
    {
        why = "no guides list";
        return false;
    }

    state.projectId = root->getProperty("projectId").toString();
    state.records.reserve(static_cast<std::size_t>(guides->size()));
    for (const auto& guideVar : *guides)
    {
        Record record;
        if (!midiGuideJson::parseGuideEntry(guideVar, record.guide,
                                            record.trackKey, record.origin,
                                            why))
            return false;
        // The document state is the only carrier that needs the owner: an entry
        // without it cannot be put back in a bucket, and guessing the host's
        // would move a track's guide to another.
        if (record.trackKey.isEmpty())
        {
            why = "guide without track key";
            return false;
        }
        state.records.push_back(std::move(record));
    }
    return true;
}
} // namespace midiGuideDocument
