#pragma once

#include <QPixmap>
#include <QString>

#include <string>

// Game pictures from the scraper's "images" command: data/json/images.json says which file under data/icons/
// belongs to which slate, talent page, core talent, talent, Pactspirit, Fate and piece of gear. They are the game's
// art and kept out of git, so every lookup returns a null pixmap when a picture is missing.

// iconDir: the folder the pictures are in when it is not data/icons (the Crafter self-check in a git worktree reads
// the main checkout's).
void loadGameImages(const QString& dataDir, const QString& iconDir = {});

// A named slate by its name ("Pedigree of Gods"); a god slate by its god, shape ("L", "T", "Box", "S") and flip.
QPixmap slateImage(const std::string& named, const std::string& god, const std::string& shape, bool flip);
QPixmap boardImage(const std::string& boardSlug);   // the page's emblem, e.g. "God_of_Might", "Prophet"
QPixmap coreTalentImage(const std::string& boardSlug, const std::string& name);   // any page's, if not this one's
QPixmap talentImage(const std::string& boardSlug, int col, int row);
QPixmap pactspiritImage(const std::string& name);   // "Red Umbrella"
QPixmap fateImage(const std::string& name);         // "Micro Fate: Fire Resistance"
QPixmap prismImage(const std::string& name);        // "Ethereal Prism: Haze", "Inverse Image"
// A Pactspirit's wheel node by its "order": 1-9 the branch, 10 the Major node, 11 the Undetermined slot, 12+ the
// Destiny slots it opens.
QPixmap pactNodeImage(const std::string& pactspirit, int order);
QPixmap gearImage(const std::string& name);         // a legendary, a base or a Vorax limb ("Vorax Limb: Chest")
QPixmap followerImage(const std::string& type);     // the type's head icon: "Witch Rat"
QPixmap followerSkillImage(const std::string& name);   // a Tartarus skill: "Origin Tartarus: Ice Shot III"
QPixmap heroImage(const std::string& treeSlug);        // the hero's portrait for a trait tree: "The_Ultimate_One"
QPixmap heroTraitImage(const std::string& treeSlug, const std::string& name);   // a trait's icon in its tree
QPixmap memoryImage(const std::string& name);          // "Memory of Origin"
// A Scent Bottle Ingredient ("Razor Leaf"): icons/ingredients/<name>.png, cut from the owner's game screenshots (tlidb
// has none).
QPixmap ingredientImage(const std::string& name);
// The Nether King slate's moving cell: frames of its ~21 s loop side by side, 7 to a row, 160 px each
// (tools/art/netherking_from_clip.py, from the owner's recording); null when not made.
QPixmap netherKingCellLoop();
// A slate look's moving nebula as the game plays it (tools/art/slate_loops_from_clips.py, from the owner's recordings):
// a film of `frames` square pictures over `seconds`, `extent` cells across, centred on the slate. Kept as JPEGs and
// decoded when shown (a few hundred frames each). Looks: a god's name, "When Sparks Set the Prairie Ablaze", "Sparks
// of Moth Fire", "Fallen Starlight", "A Corner of Divinity", "Residence of Stars". No frames when not made.
class SlateLoop {
public:
    int frames() const { return int(jpegs_.size()); }
    double seconds = 1.0;
    int extent = 3;
    bool cover = false;   // fitted over the slate (a named slate's, a Nether King cell's), not placed as a god's
    QPixmap frame(int k) const;   // decoded; the last few are kept
    std::vector<QByteArray> jpegs_;

private:
    mutable std::vector<std::pair<int, QPixmap>> recent_;
};
const SlateLoop& slateLoop(const std::string& look);
// A god's talent-page splash art (tools/art/talent_art_from_screenshots.py, from the owner's screenshots; a profession
// shows its god's) and where the board's grid lands in it, in its pixels: column 0 / row 0's centre, the step between
// columns / rows and a talent's radius. A null picture when not made.
struct TalentArt {
    QPixmap picture;
    double x0 = 0, y0 = 0, dx = 1, dy = 1, r = 1;
};
const TalentArt& talentArt(const std::string& godSlug);
// A god's round portrait from the in-game panel selection page (same tool), see-through outside the circle.
QPixmap godPortrait(const std::string& godSlug);
// One of the six Ultimate Blending Rituals (tlidb's Aromatic Talent ones, "Thrice Lucky"): its item card mark is red.
bool isUltimateRitual(const std::string& ritual);
