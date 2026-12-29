// The records of the rich character, a player of an online game with 11 to 19 KB. Included in a namespace that has the names
// String, Vector and Map: the containers of std for the data, those of XBuffer for the message. frame.hpp comes before it.
struct Position {
    float x, y, z;
};
struct Affix {
    std::uint32_t attribute;
    float value;
};
struct Gem {
    std::uint32_t id, tier;
    String name;
    Vector<Affix> bonuses;
};
struct RichItem {
    std::uint32_t id, number;
    std::uint64_t uuid, timestamp;
    String name;
    Vector<Affix> affixes;
    Vector<std::uint32_t> flags;
    ONLY_2X(std::uint32_t reserved;)   // frame.hpp
};
struct RichEquip {
    std::uint32_t id, number;
    std::uint64_t uuid, timestamp;
    std::uint32_t level;
    String name, creator;
    Vector<float> attributes;
    Vector<Gem> gems;
    std::uint32_t reserved;
};
struct Effect {
    std::uint32_t id;
    float magnitude, duration;
    String tag;
};
struct RichSkill {
    std::uint32_t id, level, cooldown;
    String name;
    Vector<Effect> effects;
};
struct Objective {
    std::uint32_t target, current, required;
    String text;
};
struct Quest {
    std::uint32_t id, status;
    std::uint64_t accepted_at;
    String title;
    Vector<Objective> objectives;
};
struct RichCharacter {
    std::uint64_t id;
    String name, guild, title;
    std::uint32_t level;
    float health, mana, speed;
    Position position;
    Map<std::uint64_t, RichItem> items;
    Vector<Position> path;
    Vector<float> attributes;
    Vector<RichEquip> equips;
    Vector<RichSkill> skills;
    Map<std::uint32_t, Quest> quests;
    ONLY_NEW(std::uint32_t reserved;)
};
