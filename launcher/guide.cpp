#include "guide.h"
#include "guide_text.h"
#include <windows.h>

static std::wstring widen(const std::string &s) {
    std::wstring out(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], (int)out.size());
    return out;
}

std::vector<std::string> split_words(const std::string &s, char sep) {
    std::vector<std::string> out;
    std::string part;
    for (char c : s + sep) {
        if (c != sep) part += c;
        else if (!part.empty()) { out.push_back(part); part.clear(); }
    }
    return out;
}

std::vector<Step> guide_steps(const std::string &room, const std::string &exit_code, const std::string &file_code) {
    std::vector<Step> steps;
    std::string all = GUIDE_TEXT, heading = "\n[" + room + "]\n";
    size_t start = all.find(heading);
    if (start == std::string::npos) {
        steps.push_back({L"Enter this pattern on the room's safe to get out.", {{Figure::CODE, exit_code}}});
        steps.push_back({L"Optional: enter this second pattern on the same safe for the secret file.",
                         {{Figure::CODE, file_code}}});
        return steps;
    }
    start += heading.size();
    std::string body = all.substr(start, all.find("\n[", start) - start);

    Step step;
    for (auto &line : split_words(body, '\n')) {
        std::string text;
        for (size_t i = 0; i < line.size(); i++) {
            if (line.compare(i, 2, "\\n") == 0) { text += '\n'; i++; continue; }
            size_t end = line[i] == '{' ? line.find('}', i) : std::string::npos;
            if (end == std::string::npos) { text += line[i]; continue; }
            std::string mark = line.substr(i + 1, end - i - 1);
            if (mark == "exit") step.figures.push_back({Figure::CODE, exit_code});
            else if (mark == "file") step.figures.push_back({Figure::CODE, file_code});
            else if (mark.compare(0, 6, "table ") == 0) step.figures.push_back({Figure::TABLE, mark.substr(6)});
            else if (mark.compare(0, 5, "draw ") == 0) step.figures.push_back({Figure::DRAWING, mark.substr(5)});
            i = end;
        }
        step.text = widen(text);
        steps.push_back(step);
        step = Step();
    }
    return steps;
}
