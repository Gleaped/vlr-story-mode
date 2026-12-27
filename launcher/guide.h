// The written puzzle steps, from guide.txt.
#pragma once
#include <string>
#include <vector>

struct Figure {
    enum Kind { CODE, TABLE, DRAWING } kind;
    std::string data;  // Nine cells for CODE, otherwise the markup described in guide.txt.
};
struct Step { std::wstring text; std::vector<Figure> figures; };

// The steps for a room, with this save's codes filled in.
std::vector<Step> guide_steps(const std::string &room, const std::string &exit_code, const std::string &file_code);

std::vector<std::string> split_words(const std::string &s, char sep);
