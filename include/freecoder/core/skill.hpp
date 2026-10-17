#ifndef FREECODER_CORE_SKILL_HPP
#define FREECODER_CORE_SKILL_HPP

#include <string>
#include <map>
#include <memory>
#include <filesystem>

namespace freecoder {

struct Logger;

class SkillRegistry {
public:
    struct Skill {
        std::string name;
        std::string description;
        std::string location;
        std::map<std::string, std::string> metadata;
    };

    void initialize(const std::string& workdir);
    const Skill& get(const std::string& name) const;

private:
    std::map<std::string, Skill> skills_;
};

} // namespace freecoder

#endif // FREECODER_CORE_SKILL_HPP
