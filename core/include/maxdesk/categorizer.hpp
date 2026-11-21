// MaxDesk core — explainable sound categorisation (DSP fuzzy rules + filename/folder hints).
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "maxdesk/features.hpp"

namespace maxdesk {

enum class Category {
    Kick, Snare, Clap, HiHatClosed, HiHatOpen, Cymbal, Tom, Percussion,
    RaveStab, PianoHit, Bass, Vocal, Loop, Break, FX, Other,
    Count
};

const char* categoryId(Category c);     // schema id: "rave_stab"
const char* categoryLabel(Category c);  // UI/bank label: "Rave Stabs"
bool categoryFromId(const std::string& id, Category& out);
uint16_t es2CategoryFor(Category c);    // Korg ES2 OSC category id
/// Slice classes used in .slice manifests.
const char* drumSliceClass(Category c); // "kick" | "snare" | "hat" | "perc"

struct CategoryScore {
    Category category;
    float score;  // 0..1, normalised across classes
};

struct Classification {
    Category best = Category::Other;
    float confidence = 0;
    std::vector<CategoryScore> ranked;   // descending
    std::vector<std::string> reasons;    // human-readable evidence, shown on the CRT readout
    bool nameHintUsed = false;
};

/// Seam for a trained model later; the rule engine is the default implementation.
class ICategoryModel {
public:
    virtual ~ICategoryModel() = default;
    virtual Classification classify(const Features& f, const std::string& pathHint) const = 0;
};

class Categorizer : public ICategoryModel {
public:
    struct Options {
        float nameHintWeight = 0.5f;   // blend: (1-w)·DSP + w·name, only when the name/folder/CD-track title matches
        bool useNameHints = true;
    };
    Categorizer() = default;
    explicit Categorizer(Options o) : opt_(o) {}
    Classification classify(const Features& f, const std::string& pathHint = "") const override;
    /// Restricted to kick / snare / hat / perc for break slices (name hints disabled).
    Classification classifyDrumSlice(const Features& f) const;

private:
    Options opt_;
};

}  // namespace maxdesk
