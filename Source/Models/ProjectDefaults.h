#pragma once

// Defaults for newly created Projects (0.6.4). SettingsManager updates these
// from config before any editor project is built. Saved projects carry their
// own pitchReferenceHz / timelineGridDivision and are not overwritten.
namespace ProjectDefaults
{
inline int &pitchReferenceHz()
{
    static int value = 440;
    return value;
}

inline int &gridDivision()
{
    static int value = 4; // TimelineGridDivision::Quarter
    return value;
}

inline bool isValidGridDivision(int value)
{
    return value == 1 || value == 2 || value == 4 || value == 8 ||
           value == 16 || value == 32 || value == 128 || value == 256 ||
           value == 512 || value == 1024 || value == 2048;
}
} // namespace ProjectDefaults
