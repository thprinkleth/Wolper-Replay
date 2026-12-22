#pragma once

#include <string>

// What a replay's name says, the way a player reads it. A generated name such
// as "Vivian_sg_jaguarfalls_p_20261222_213400" is Vivian on Jaguar Falls; any
// other is what the player typed, with the spaces back that a file name
// can't hold.
struct ReplayTitle {
    // Empty unless the name was generated.
    std::string champion;
    // The map of a generated name, else the name.
    std::string name;
    // What part of its replay a clip is, such as "5:12 to 5:42".
    std::string clip;

    // "Vivian on Jaguar Falls".
    std::string Subject() const;
    // The subject and, for a clip, which part it is.
    std::string Line() const;

    // For a name or file name. What was read is kept, so it can be asked for
    // every frame.
    static ReplayTitle Of(const std::string& name);
};
