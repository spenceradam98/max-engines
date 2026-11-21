#include "maxdesk/speech.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cmath>
#include <map>
#include <sstream>
#include <unordered_map>

#include "maxdesk/dsp.hpp"
#include "maxdesk/vox.hpp"

namespace maxdesk {

namespace {

constexpr double kPiD = 3.14159265358979323846;

// ================================================================================================================
// Phonemes
// ================================================================================================================
enum Kind : char { kVowel = 'v', kDiph = 'd', kApprox = 'a', kNasal = 'n', kFric = 'f', kStop = 's', kAffric = 'c', kAsp = 'h' };

struct Ph {
    Kind kind;
    float f1, f2, f3, b1, b2, b3;
    float e1 = 0, e2 = 0, e3 = 0;   // diphthong end target
    float av = 1, af = 0, ah = 0;
    float fricF = 5000, fricBW = 2000, bypass = 0;
    float dur = 100;                 // ms at rate 1
    bool voiced = true;
    float burstF = 0, burstBypass = 0;
};

Ph vowel(float f1, float f2, float f3, float b1, float b2, float b3, float dur) {
    Ph p{kVowel, f1, f2, f3, b1, b2, b3};
    p.dur = dur;
    return p;
}
Ph diph(float f1, float f2, float f3, float e1, float e2, float e3, float dur) {
    Ph p{kDiph, f1, f2, f3, 70, 90, 150};
    p.e1 = e1; p.e2 = e2; p.e3 = e3; p.dur = dur;
    return p;
}
Ph approx(float f1, float f2, float f3, float dur, float av = 0.75f) {
    Ph p{kApprox, f1, f2, f3, 70, 100, 150};
    p.dur = dur; p.av = av;
    return p;
}
Ph nasal(float f1, float f2, float f3, float dur) {
    Ph p{kNasal, f1, f2, f3, 60, 200, 200};
    p.dur = dur; p.av = 0.6f;
    return p;
}
Ph fric(float f1, float f2, float f3, bool voiced, float af, float fricF, float fricBW, float bypass, float dur) {
    Ph p{kFric, f1, f2, f3, 90, 120, 200};
    p.voiced = voiced; p.av = voiced ? 0.45f : 0.f; p.af = af; p.fricF = fricF; p.fricBW = fricBW; p.bypass = bypass; p.dur = dur;
    return p;
}
Ph stop(float f1, float f2, float f3, bool voiced, float burstF, float burstBypass, float dur) {
    Ph p{kStop, f1, f2, f3, 90, 130, 200};
    p.voiced = voiced; p.av = 0; p.burstF = burstF; p.burstBypass = burstBypass; p.dur = dur;
    return p;
}

const std::map<std::string, Ph>& phonemeTable() {
    static const std::map<std::string, Ph> t = [] {
        std::map<std::string, Ph> m;
        m["IY"] = vowel(300, 2200, 2960, 45, 200, 400, 120);
        m["IH"] = vowel(400, 1850, 2570, 50, 100, 140, 85);
        m["EH"] = vowel(550, 1700, 2500, 60, 90, 200, 100);
        m["AE"] = vowel(680, 1650, 2450, 70, 150, 320, 130);
        m["AA"] = vowel(730, 1100, 2550, 130, 70, 160, 130);
        m["AO"] = vowel(590, 900, 2550, 90, 100, 80, 130);
        m["AH"] = vowel(640, 1200, 2500, 80, 50, 140, 90);
        m["UH"] = vowel(450, 1050, 2300, 80, 100, 80, 85);
        m["UW"] = vowel(320, 900, 2250, 65, 110, 140, 120);
        m["ER"] = vowel(480, 1300, 1600, 100, 60, 110, 130);
        m["AX"] = vowel(520, 1400, 2400, 100, 60, 110, 60);
        m["EY"] = diph(480, 1750, 2520, 330, 2200, 2650, 150);
        m["AY"] = diph(700, 1200, 2550, 400, 1900, 2550, 170);
        m["OY"] = diph(560, 900, 2400, 380, 1850, 2450, 180);
        m["AW"] = diph(700, 1250, 2550, 450, 900, 2350, 170);
        m["OW"] = diph(550, 1050, 2350, 400, 850, 2300, 150);
        m["W"] = approx(290, 620, 2150, 60);
        m["Y"] = approx(260, 2100, 3020, 60);
        m["R"] = approx(320, 1060, 1380, 65);
        m["L"] = approx(330, 1050, 2880, 60);
        m["M"] = nasal(480, 1270, 2130, 70);
        m["N"] = nasal(480, 1450, 2550, 60);
        m["NG"] = nasal(480, 1900, 2700, 70);
        m["F"] = fric(340, 1100, 2080, false, 0.55f, 7500, 6000, 0.85f, 100);
        m["V"] = fric(240, 1100, 2080, true, 0.35f, 7500, 6000, 0.85f, 65);
        m["TH"] = fric(320, 1290, 2540, false, 0.4f, 6500, 6000, 0.9f, 95);
        m["DH"] = fric(270, 1290, 2540, true, 0.25f, 6500, 6000, 0.9f, 50);
        m["S"] = fric(320, 1400, 2530, false, 0.9f, 6200, 3000, 0.1f, 110);
        m["Z"] = fric(240, 1400, 2530, true, 0.6f, 6200, 3000, 0.1f, 80);
        m["SH"] = fric(300, 1840, 2750, false, 0.9f, 2900, 1800, 0.05f, 120);
        m["ZH"] = fric(300, 1840, 2750, true, 0.6f, 2900, 1800, 0.05f, 80);
        Ph hh{kAsp, 500, 1500, 2500, 200, 200, 300};
        hh.av = 0; hh.ah = 0.6f; hh.dur = 65; hh.voiced = false;
        m["HH"] = hh;
        m["P"] = stop(400, 900, 2150, false, 1200, 0.9f, 90);
        m["B"] = stop(250, 900, 2150, true, 1200, 0.9f, 75);
        m["T"] = stop(400, 1700, 2600, false, 4500, 0.2f, 85);
        m["D"] = stop(250, 1700, 2600, true, 4500, 0.2f, 70);
        m["K"] = stop(350, 1950, 2800, false, 2300, 0.05f, 90);
        m["G"] = stop(250, 1950, 2800, true, 2300, 0.05f, 75);
        Ph ch = stop(350, 1840, 2750, false, 3000, 0.05f, 70);
        ch.kind = kAffric;
        m["CH"] = ch;
        Ph jh = stop(250, 1840, 2750, true, 3000, 0.05f, 60);
        jh.kind = kAffric;
        m["JH"] = jh;
        return m;
    }();
    return t;
}

bool isVowelPh(const std::string& p) {
    auto it = phonemeTable().find(p);
    return it != phonemeTable().end() && (it->second.kind == kVowel || it->second.kind == kDiph);
}

// ================================================================================================================
// Dictionary (common words + the vocabulary of vocal stabs)
// ================================================================================================================
const std::unordered_map<std::string, std::string>& dictionary() {
    static const std::unordered_map<std::string, std::string> d = {
        {"A", "AX"}, {"AN", "AE N"}, {"THE", "DH AX"}, {"OF", "AX V"}, {"TO", "T UW"}, {"AND", "AE1 N D"}, {"IN", "IH N"},
        {"IS", "IH Z"}, {"IT", "IH T"}, {"YOU", "Y UW1"}, {"THAT", "DH AE1 T"}, {"HE", "HH IY1"}, {"SHE", "SH IY1"},
        {"WAS", "W AA Z"}, {"FOR", "F AO R"}, {"ON", "AA1 N"}, {"ARE", "AA R"}, {"WITH", "W IH DH"}, {"AS", "AE Z"},
        {"I", "AY1"}, {"HIS", "HH IH Z"}, {"THEY", "DH EY1"}, {"BE", "B IY"}, {"AT", "AE T"}, {"ONE", "W AH1 N"},
        {"HAVE", "HH AE1 V"}, {"THIS", "DH IH1 S"}, {"FROM", "F R AH M"}, {"OR", "AO R"}, {"HAD", "HH AE D"},
        {"BY", "B AY"}, {"BUT", "B AH T"}, {"WHAT", "W AH1 T"}, {"SOME", "S AH1 M"}, {"WE", "W IY1"}, {"CAN", "K AE1 N"},
        {"OUT", "AW1 T"}, {"OTHER", "AH1 DH ER"}, {"WERE", "W ER"}, {"ALL", "AO1 L"}, {"THERE", "DH EH1 R"},
        {"WHEN", "W EH1 N"}, {"UP", "AH1 P"}, {"USE", "Y UW1 Z"}, {"YOUR", "Y AO1 R"}, {"HOW", "HH AW1"},
        {"SAID", "S EH1 D"}, {"EACH", "IY1 CH"}, {"DO", "D UW1"}, {"DOES", "D AH1 Z"}, {"DONE", "D AH1 N"},
        {"NOT", "N AA1 T"}, {"NO", "N OW1"}, {"YES", "Y EH1 S"}, {"YEAH", "Y EH1 AX"}, {"YO", "Y OW1"}, {"OH", "OW1"},
        {"MY", "M AY1"}, {"ME", "M IY1"}, {"WHO", "HH UW1"}, {"WHY", "W AY1"}, {"WHERE", "W EH1 R"}, {"HERE", "HH IY1 R"},
        {"COME", "K AH1 M"}, {"GO", "G OW1"}, {"GET", "G EH1 T"}, {"GOT", "G AA1 T"}, {"GIVE", "G IH1 V"},
        {"LOVE", "L AH1 V"}, {"LIVE", "L IH1 V"}, {"MOVE", "M UW1 V"}, {"BODY", "B AA1 D IY"}, {"PEOPLE", "P IY1 P AX L"},
        {"MUSIC", "M Y UW1 Z IH K"}, {"DANCE", "D AE1 N S"}, {"FLOOR", "F L AO1 R"}, {"BASS", "B EY1 S"},
        {"DRUM", "D R AH1 M"}, {"DRUMS", "D R AH1 M Z"}, {"BEAT", "B IY1 T"}, {"BREAK", "B R EY1 K"}, {"DROP", "D R AA1 P"},
        {"RINSE", "R IH1 N S"}, {"REWIND", "R IY0 W AY1 N D"}, {"SELECTA", "S AX L EH1 K T AX"},
        {"SELECTOR", "S AX L EH1 K T ER"}, {"JUNGLE", "JH AH1 NG G AX L"}, {"JUNGLIST", "JH AH1 NG G L IH S T"},
        {"MASSIVE", "M AE1 S IH V"}, {"SOUND", "S AW1 N D"}, {"SYSTEM", "S IH1 S T AX M"}, {"BOY", "B OY1"},
        {"GIRL", "G ER1 L"}, {"GIRLS", "G ER1 L Z"}, {"MC", "EH1 M S IY1"}, {"DJ", "D IY1 JH EY1"}, {"MIC", "M AY1 K"},
        {"CHECK", "CH EH1 K"}, {"ONE", "W AH1 N"}, {"TWO", "T UW1"}, {"THREE", "TH R IY1"}, {"FOUR", "F AO1 R"},
        {"FIVE", "F AY1 V"}, {"SIX", "S IH1 K S"}, {"SEVEN", "S EH1 V AX N"}, {"EIGHT", "EY1 T"}, {"NINE", "N AY1 N"},
        {"TEN", "T EH1 N"}, {"ELEVEN", "IH L EH1 V AX N"}, {"TWELVE", "T W EH1 L V"}, {"THIRTEEN", "TH ER1 T IY1 N"},
        {"TWENTY", "T W EH1 N T IY"}, {"THIRTY", "TH ER1 T IY"}, {"FORTY", "F AO1 R T IY"}, {"FIFTY", "F IH1 F T IY"},
        {"HUNDRED", "HH AH1 N D R AX D"}, {"THOUSAND", "TH AW1 Z AX N D"}, {"ZERO", "Z IY1 R OW"},
        {"MILLION", "M IH1 L Y AX N"}, {"FIFTEEN", "F IH1 F T IY1 N"}, {"EIGHTEEN", "EY1 T IY1 N"},
        {"HANDS", "HH AE1 N D Z"}, {"AIR", "EH1 R"}, {"PARTY", "P AA1 R T IY"}, {"NIGHT", "N AY1 T"}, {"TONIGHT", "T AX N AY1 T"},
        {"FEEL", "F IY1 L"}, {"FEELING", "F IY1 L IH NG"}, {"FREE", "F R IY1"}, {"FREAK", "F R IY1 K"}, {"FUNK", "F AH1 NG K"},
        {"FUNKY", "F AH1 NG K IY"}, {"SOUL", "S OW1 L"}, {"HOUSE", "HH AW1 S"}, {"TECHNO", "T EH1 K N OW"},
        {"RAVE", "R EY1 V"}, {"RAVER", "R EY1 V ER"}, {"RAVERS", "R EY1 V ER Z"}, {"HARDCORE", "HH AA1 R D K AO R"},
        {"BREAKBEAT", "B R EY1 K B IY T"}, {"ROLLER", "R OW1 L ER"}, {"ROLLIN", "R OW1 L IH N"}, {"ROLLING", "R OW1 L IH NG"},
        {"BIG", "B IH1 G"}, {"UP", "AH1 P"}, {"RUN", "R AH1 N"}, {"RUNNING", "R AH1 N IH NG"}, {"TAKE", "T EY1 K"},
        {"MAKE", "M EY1 K"}, {"NOISE", "N OY1 Z"}, {"SHOUT", "SH AW1 T"}, {"SCREAM", "S K R IY1 M"}, {"JUMP", "JH AH1 M P"},
        {"NOW", "N AW1"}, {"RIGHT", "R AY1 T"}, {"LEFT", "L EH1 F T"}, {"BACK", "B AE1 K"}, {"AGAIN", "AX G EH1 N"},
        {"ONCE", "W AH1 N S"}, {"MORE", "M AO1 R"}, {"TIME", "T AY1 M"}, {"WORLD", "W ER1 L D"}, {"KNOW", "N OW1"},
        {"LIKE", "L AY1 K"}, {"JUST", "JH AH1 S T"}, {"VERY", "V EH1 R IY"}, {"HEY", "HH EY1"}, {"WOW", "W AW1"},
        {"OK", "OW1 K EY1"}, {"OKAY", "OW1 K EY1"}, {"PLEASE", "P L IY1 Z"}, {"THANK", "TH AE1 NG K"}, {"THANKS", "TH AE1 NG K S"},
        {"HELLO", "HH AX L OW1"}, {"GOODBYE", "G UH D B AY1"}, {"GOOD", "G UH1 D"}, {"BAD", "B AE1 D"}, {"WANT", "W AA1 N T"},
        {"NEED", "N IY1 D"}, {"SAY", "S EY1"}, {"SAYS", "S EH1 Z"}, {"SEE", "S IY1"}, {"WATCH", "W AA1 CH"}, {"LISTEN", "L IH1 S AX N"},
        {"HEAR", "HH IY1 R"}, {"STOP", "S T AA1 P"}, {"START", "S T AA1 R T"}, {"PLAY", "P L EY1"}, {"PLAYING", "P L EY1 IH NG"},
        {"TRACK", "T R AE1 K"}, {"COMPUTER", "K AX M P Y UW1 T ER"}, {"ROBOT", "R OW1 B AA T"}, {"SYNTHESIZER", "S IH1 N TH AX S AY Z ER"},
        {"MACHINE", "M AX SH IY1 N"}, {"ELECTRIC", "IH L EH1 K T R IH K"}, {"ELECTRO", "IH L EH1 K T R OW"},
        {"SPEAK", "S P IY1 K"}, {"SPELL", "S P EH1 L"}, {"MAX", "M AE1 K S"}, {"SAMPLE", "S AE1 M P AX L"},
        {"TRACKER", "T R AE1 K ER"}, {"ARE", "AA1 R"}, {"AIN'T", "EY1 N T"}, {"DON'T", "D OW1 N T"}, {"CAN'T", "K AE1 N T"},
        {"WON'T", "W OW1 N T"}, {"IT'S", "IH1 T S"}, {"I'M", "AY1 M"}, {"YOU'RE", "Y AO1 R"}, {"WE'RE", "W IY1 R"},
        {"THEY'RE", "DH EH1 R"}, {"LET'S", "L EH1 T S"}, {"THAT'S", "DH AE1 T S"}, {"WHAT'S", "W AH1 T S"},
        {"ACTION", "AE1 K SH AX N"}, {"ALRIGHT", "AO L R AY1 T"}, {"ANOTHER", "AX N AH1 DH ER"}, {"ANYTHING", "EH1 N IY TH IH NG"},
        {"BABY", "B EY1 B IY"}, {"BEEN", "B IH1 N"}, {"BECAUSE", "B IH K AO1 Z"}, {"BEFORE", "B IH F AO1 R"},
        {"BROTHER", "B R AH1 DH ER"}, {"SISTER", "S IH1 S T ER"}, {"CRAZY", "K R EY1 Z IY"}, {"CROWD", "K R AW1 D"},
        {"DEEP", "D IY1 P"}, {"DOWN", "D AW1 N"}, {"EVERYBODY", "EH1 V R IY B AA D IY"}, {"EVERYONE", "EH1 V R IY W AH N"},
        {"FIRE", "F AY1 ER"}, {"FRIEND", "F R EH1 N D"}, {"FUTURE", "F Y UW1 CH ER"}, {"HEART", "HH AA1 R T"},
        {"HIGH", "HH AY1"}, {"HIGHER", "HH AY1 ER"}, {"KILLER", "K IH1 L ER"}, {"LADY", "L EY1 D IY"}, {"LIGHT", "L AY1 T"},
        {"LIGHTS", "L AY1 T S"}, {"LOUD", "L AW1 D"}, {"LOUDER", "L AW1 D ER"}, {"MIND", "M AY1 N D"}, {"MONEY", "M AH1 N IY"},
        {"NEVER", "N EH1 V ER"}, {"OVER", "OW1 V ER"}, {"POWER", "P AW1 ER"}, {"READY", "R EH1 D IY"}, {"REAL", "R IY1 L"},
        {"ROCK", "R AA1 K"}, {"SHAKE", "SH EY1 K"}, {"SHOW", "SH OW1"}, {"STEP", "S T EH1 P"}, {"STYLE", "S T AY1 L"},
        {"TELL", "T EH1 L"}, {"THING", "TH IH1 NG"}, {"THROUGH", "TH R UW1"}, {"TOGETHER", "T AX G EH1 DH ER"},
        {"TURN", "T ER1 N"}, {"VOICE", "V OY1 S"}, {"WAY", "W EY1"}, {"WELCOME", "W EH1 L K AX M"}, {"WOMAN", "W UH1 M AX N"},
        {"WOMEN", "W IH1 M AX N"}, {"WORD", "W ER1 D"}, {"WORK", "W ER1 K"}, {"YEAR", "Y IH1 R"}, {"BEEP", "B IY1 P"},
        {"BOOM", "B UW1 M"}, {"BLEEP", "B L IY1 P"}, {"WICKED", "W IH1 K IH D"}, {"BADMAN", "B AE1 D M AE N"},
        {"BLAZE", "B L EY1 Z"}, {"FRESH", "F R EH1 SH"}, {"SMASH", "S M AE1 SH"}, {"CLASSIC", "K L AE1 S IH K"},
        {"PULL", "P UH1 L"}, {"PUSH", "P UH1 SH"}, {"SUB", "S AH1 B"}, {"WOBBLE", "W AA1 B AX L"}, {"ACID", "AE1 S IH D"},
        {"VINYL", "V AY1 N AX L"}, {"FOURTEEN", "F AO1 R T IY1 N"}, {"SIXTEEN", "S IH1 K S T IY1 N"},
        {"SEVENTEEN", "S EH1 V AX N T IY1 N"}, {"NINETEEN", "N AY1 N T IY1 N"}, {"SIXTY", "S IH1 K S T IY"},
        {"SEVENTY", "S EH1 V AX N T IY"}, {"EIGHTY", "EY1 T IY"}, {"NINETY", "N AY1 N T IY"}, {"WEATHER", "W EH1 DH ER"},
        {"RHYTHM", "R IH1 DH AX M"}, {"TELEPHONE", "T EH1 L AX F OW N"}, {"MINUS", "M AY1 N AX S"}, {"BEAUTIFUL", "B Y UW1 T IH F AX L"},
        {"SEQUENCER", "S IY1 K W AX N S ER"}, {"BIRTHDAY", "B ER1 TH D EY"}, {"HAPPY", "HH AE1 P IY"}, {"MOUNTAIN", "M AW1 N T AX N"},
        {"GARAGE", "G AX R AA1 ZH"}, {"WONDERFUL", "W AH1 N D ER F AX L"}, {"DUBSTEP", "D AH1 B S T EH P"}, {"SPEECH", "S P IY1 CH"},
        {"TALKBOX", "T AO1 K B AA K S"}, {"VOCODER", "V OW1 K OW D ER"}, {"SYNTH", "S IH1 N TH"}, {"BANK", "B AE1 NG K"},
        {"BREAKS", "B R EY1 K S"}, {"SAMPLES", "S AE1 M P AX L Z"}, {"DEEJAY", "D IY1 JH EY"}, {"WHEEL", "W IY1 L"}, {"UP", "AH1 P"}, {"RECORD", "R EH1 K ER D"}, {"STUDIO", "S T UW1 D IY OW"}, {"AMEN", "AA1 M EH1 N"},
    };
    return d;
}

const std::vector<std::string>& functionWords() {
    static const std::vector<std::string> w = {"A", "AN", "THE", "OF", "TO", "IN", "IS", "IT", "AS", "AT", "BY", "FOR", "FROM",
                                               "OR", "AND", "BUT", "BE", "WAS", "WERE", "HIS", "HER", "ARE", "WITH", "ON"};
    return w;
}

// ================================================================================================================
// Letter-to-sound (NRL-style rules: left context, match, right context → phonemes)
// ================================================================================================================
struct Rule { const char* left; const char* match; const char* right; const char* out; };

// clang-format off
const Rule kRules[] = {
    // A
    {"", "A", " ", "AX"}, {" ", "ARE", " ", "AA R"}, {" ", "AR", "O", "AX R"}, {"", "AR", "#", "EH R"}, {"^", "AS", "#", "EY S"},
    {"", "A", "WA", "AX"}, {"", "AW", "", "AO"}, {" :", "ANY", "", "EH N IY"}, {"", "A", "^+#", "EY"}, {"#:", "ALLY", "", "AX L IY"},
    {" ", "AL", "#", "AX L"}, {"", "AGAIN", "", "AX G EH N"}, {"#:", "AG", "E", "IH JH"}, {"", "A", "^+:#", "AE"},
    {" :", "A", "^+ ", "EY"}, {"", "A", "^%", "EY"}, {" ", "ARR", "", "AX R"}, {"", "ARR", "", "AE R"}, {" :", "AR", " ", "AA R"},
    {"", "AR", " ", "ER"}, {"", "AR", "", "AA R"}, {"", "AIR", "", "EH R"}, {"", "AI", "", "EY"}, {"", "AY", "", "EY"},
    {"", "AU", "", "AO"}, {"#:", "AL", " ", "AX L"}, {"#:", "ALS", " ", "AX L Z"}, {"", "ALK", "", "AO K"}, {"", "AL", "^", "AO L"},
    {" :", "ABLE", "", "EY B AX L"}, {"", "ABLE", "", "AX B AX L"}, {"", "ANG", "+", "EY N JH"}, {"", "ATION", "", "EY SH AX N"},
    {"", "A", "", "AE"},
    // B
    {" ", "BE", "^#", "B IH"}, {"", "BEING", "", "B IY IH NG"}, {" ", "BOTH", " ", "B OW TH"}, {" ", "BUS", "#", "B IH Z"},
    {"", "BUIL", "", "B IH L"}, {"", "BB", "", "B"}, {"", "B", "", "B"},
    // C
    {" ", "CH", "^", "K"}, {"^E", "CH", "", "K"}, {"", "CH", "", "CH"}, {" S", "CI", "#", "S AY"}, {"", "CI", "A", "SH"},
    {"", "CI", "O", "SH"}, {"", "CI", "EN", "SH"}, {"", "C", "+", "S"}, {"", "CK", "", "K"}, {"", "COM", "%", "K AH M"},
    {"", "CC", "+", "K S"}, {"", "C", "", "K"},
    // D
    {"#:", "DED", " ", "D IH D"}, {".E", "D", " ", "D"}, {"#:^E", "D", " ", "T"}, {" ", "DE", "^#", "D IH"}, {" ", "DO", " ", "D UW"},
    {" ", "DOES", "", "D AH Z"}, {" ", "DOING", "", "D UW IH NG"}, {" ", "DOW", "", "D AW"}, {"", "DU", "A", "JH UW"},
    {"", "DD", "", "D"}, {"", "D", "", "D"},
    // E
    {"#:", "E", " ", ""}, {" :", "E", " ", "IY"}, {"#", "ED", " ", "D"}, {"#:", "E", "D ", ""}, {"", "EV", "ER", "EH V"},
    {"", "E", "^%", "IY"}, {"", "ERI", "#", "IY R IY"}, {"", "ERI", "", "EH R IH"}, {"#:", "ER", "#", "ER"}, {"", "ER", "#", "EH R"},
    {"", "ER", "", "ER"}, {" ", "EVEN", "", "IY V EH N"}, {"#:", "E", "W", ""}, {"@", "EW", "", "UW"}, {"", "EW", "", "Y UW"},
    {"", "E", "O", "IY"}, {"#:&", "ES", " ", "IH Z"}, {"#:", "E", "S ", ""}, {"#:", "ELY", " ", "L IY"},
    {"#:", "EMENT", "", "M EH N T"}, {"", "EFUL", "", "F UH L"}, {"", "EE", "", "IY"}, {"", "EARN", "", "ER N"},
    {" ", "EAR", "^", "ER"}, {"", "EAD", "", "EH D"}, {"#:", "EA", " ", "IY AX"}, {"", "EA", "SU", "EH"}, {"", "EA", "", "IY"},
    {"", "EIGH", "", "EY"}, {"", "EI", "", "IY"}, {" ", "EYE", "", "AY"}, {"", "EY", "", "IY"}, {"", "EU", "", "Y UW"},
    {"", "E", "", "EH"},
    // F
    {"", "FUL", "", "F UH L"}, {"", "FF", "", "F"}, {"", "F", "", "F"},
    // G
    {"", "GIV", "", "G IH V"}, {" ", "G", "I^", "G"}, {"", "GE", "T", "G EH"}, {"SU", "GGES", "", "G JH EH S"}, {"", "GG", "", "G"},
    {" B#", "G", "", "G"}, {"", "G", "+", "JH"}, {"", "GREAT", "", "G R EY T"}, {"#", "GH", "", ""}, {"", "G", "", "G"},
    // H
    {" ", "HAV", "", "HH AE V"}, {" ", "HERE", "", "HH IY R"}, {" ", "HOUR", "", "AW ER"}, {"", "HOW", "", "HH AW"},
    {"", "H", "#", "HH"}, {"", "H", "", ""},
    // I
    {" ", "IN", "", "IH N"}, {" ", "I", " ", "AY"}, {"", "IN", "D", "AY N"}, {"", "IER", "", "IY ER"}, {"#:R", "IED", "", "IY D"},
    {"", "IED", " ", "AY D"}, {"", "IEN", "", "IY EH N"}, {"", "IE", "T", "AY EH"}, {" :", "I", "%", "AY"}, {"", "I", "%", "IY"},
    {"", "IE", "", "IY"}, {"", "I", "^+:#", "IH"}, {"", "IR", "#", "AY R"}, {"", "IZ", "%", "AY Z"}, {"", "IS", "%", "AY Z"},
    {"", "I", "D%", "AY"}, {"+^", "I", "^+", "IH"}, {"", "I", "T%", "AY"}, {"#:^", "I", "^+", "IH"}, {"", "I", "^+", "AY"},
    {"", "IR", "", "ER"}, {"", "IGH", "", "AY"}, {"", "ILD", "", "AY L D"}, {"", "IGN", " ", "AY N"}, {"", "IGN", "^", "AY N"},
    {"", "IGN", "%", "AY N"}, {"", "IQUE", "", "IY K"}, {"", "ION", "", "AX N"}, {"", "I", "", "IH"},
    // J K L M
    {"", "J", "", "JH"}, {" ", "K", "N", ""}, {"", "K", "", "K"},
    {"", "LO", "C#", "L OW"}, {"L", "L", "", ""}, {"#:^", "L", "%", "AX L"}, {"", "LEAD", "", "L IY D"}, {"", "L", "", "L"},
    {"", "MOV", "", "M UW V"}, {"", "MM", "", "M"}, {"", "M", "", "M"},
    // N
    {"E", "NG", "+", "N JH"}, {"", "NG", "R", "NG G"}, {"", "NG", "#", "NG G"}, {"", "NGL", "%", "NG G AX L"}, {"", "NG", "", "NG"},
    {"", "NK", "", "NG K"}, {" ", "NOW", " ", "N AW"}, {"", "NN", "", "N"}, {"", "N", "", "N"},
    // O
    {"", "OF", " ", "AX V"}, {"", "OROUGH", "", "ER OW"}, {"#:", "OR", " ", "ER"}, {"#:", "ORS", " ", "ER Z"}, {"", "OR", "", "AO R"},
    {" ", "ONE", "", "W AH N"}, {"", "OW", "", "OW"}, {" ", "OVER", "", "OW V ER"}, {"", "OV", "", "AH V"}, {"", "O", "^%", "OW"},
    {"", "O", "^EN", "OW"}, {"", "O", "^I#", "OW"}, {"", "OL", "D", "OW L"}, {"", "OUGHT", "", "AO T"}, {"", "OUGH", "", "AH F"},
    {" ", "OU", "", "AW"}, {"H", "OU", "S#", "AW"}, {"", "OUS", "", "AX S"}, {"", "OUR", "", "AO R"}, {"", "OULD", "", "UH D"},
    {"^", "OU", "^L", "AH"}, {"", "OUP", "", "UW P"}, {"", "OU", "", "AW"}, {"", "OY", "", "OY"}, {"", "OING", "", "OW IH NG"},
    {"", "OI", "", "OY"}, {"", "OOR", "", "AO R"}, {"", "OOK", "", "UH K"}, {"", "OOD", "", "UH D"}, {"", "OO", "", "UW"},
    {"", "O", "E", "OW"}, {"", "O", " ", "OW"}, {"", "OA", "", "OW"}, {" ", "ONLY", "", "OW N L IY"}, {" ", "ONCE", "", "W AH N S"},
    {"C", "O", "N", "AA"}, {"", "O", "NG", "AO"}, {" :^", "O", "N", "AH"}, {"I", "ON", "", "AX N"}, {"#:", "ON", " ", "AX N"},
    {"#^", "ON", "", "AX N"}, {"", "O", "ST ", "OW"}, {"", "OF", "^", "AO F"}, {"", "OTHER", "", "AH DH ER"}, {"", "OSS", " ", "AO S"},
    {"#:^", "OM", "", "AH M"}, {"", "O", "", "AA"},
    // P Q R
    {"", "PH", "", "F"}, {"", "PEOP", "", "P IY P"}, {"", "POW", "", "P AW"}, {"", "PUT", " ", "P UH T"}, {"", "PP", "", "P"},
    {"", "P", "", "P"},
    {"", "QUAR", "", "K W AO R"}, {"", "QU", "", "K W"}, {"", "Q", "", "K"},
    {" ", "RE", "^#", "R IY"}, {"", "RR", "", "R"}, {"", "R", "", "R"},
    // S
    {"", "SH", "", "SH"}, {"#", "SION", "", "ZH AX N"}, {"", "SOME", "", "S AH M"}, {"#", "SUR", "#", "ZH ER"}, {"", "SUR", "#", "SH ER"},
    {"#", "SU", "#", "ZH UW"}, {"#", "SSU", "#", "SH UW"}, {"#", "SED", " ", "Z D"}, {"#", "S", "#", "Z"}, {"", "SAID", "", "S EH D"},
    {"^", "SION", "", "SH AX N"}, {"", "S", "S", ""}, {".", "S", " ", "Z"}, {"#:.E", "S", " ", "Z"}, {"#:^##", "S", " ", "Z"},
    {"#:^#", "S", " ", "S"}, {"U", "S", " ", "S"}, {" :#", "S", " ", "Z"}, {" ", "SCH", "", "S K"}, {"", "S", "C+", ""},
    {"#", "SM", "", "Z M"}, {"", "S", "", "S"},
    // T
    {" ", "THE", " ", "DH AX"}, {"", "TO", " ", "T UW"}, {"", "THAT", " ", "DH AE T"}, {" ", "THIS", " ", "DH IH S"},
    {" ", "THEY", "", "DH EY"}, {" ", "THERE", "", "DH EH R"}, {"", "THER", "", "DH ER"}, {"", "THEIR", "", "DH EH R"},
    {" ", "THAN", " ", "DH AE N"}, {" ", "THEM", " ", "DH EH M"}, {"", "THESE", " ", "DH IY Z"}, {" ", "THEN", "", "DH EH N"},
    {"", "THROUGH", "", "TH R UW"}, {"", "THOSE", "", "DH OW Z"}, {"", "THOUGH", " ", "DH OW"}, {" ", "THUS", "", "DH AH S"},
    {"", "TH", "", "TH"}, {"#:", "TED", " ", "T IH D"}, {"S", "TI", "#N", "CH"}, {"", "TI", "O", "SH"}, {"", "TI", "A", "SH"},
    {"", "TIEN", "", "SH AX N"}, {"", "TUR", "#", "CH ER"}, {"", "TU", "A", "CH UW"}, {" ", "TWO", "", "T UW"}, {"", "TT", "", "T"},
    {"", "T", "", "T"},
    // U
    {" ", "UN", "I", "Y UW N"}, {" ", "UN", "", "AH N"}, {" ", "UPON", "", "AX P AO N"}, {"@", "UR", "#", "UH R"},
    {"", "UR", "#", "Y UH R"}, {"", "UR", "", "ER"}, {"", "U", "^ ", "AH"}, {"", "U", "^^", "AH"}, {"", "UY", "", "AY"},
    {" G", "U", "#", ""}, {"G", "U", "%", ""}, {"G", "U", "#", "W"}, {"#N", "U", "", "Y UW"}, {"@", "U", "", "UW"},
    {"", "U", "", "Y UW"},
    // V W X Y Z
    {"", "VIEW", "", "V Y UW"}, {"", "V", "", "V"},
    {" ", "WERE", "", "W ER"}, {"", "WA", "S", "W AA"}, {"", "WA", "T", "W AA"}, {"", "WHERE", "", "W EH R"}, {"", "WHAT", "", "W AH T"},
    {"", "WHOL", "", "HH OW L"}, {"", "WHO", "", "HH UW"}, {"", "WH", "", "W"}, {"", "WAR", "", "W AO R"}, {"", "WOR", "^", "W ER"},
    {"", "WR", "", "R"}, {"", "W", "", "W"},
    {" ", "X", "", "Z"}, {"", "X", "", "K S"},
    {"", "YOUNG", "", "Y AH NG"}, {" ", "YOU", "", "Y UW"}, {" ", "YES", "", "Y EH S"}, {" ", "Y", "", "Y"}, {"#:^", "Y", " ", "IY"},
    {"#:^", "Y", "I", "IY"}, {" :", "Y", " ", "AY"}, {" :", "Y", "#", "AY"}, {" :", "Y", "^+:#", "IH"}, {" :", "Y", "^#", "AY"},
    {"", "Y", "", "IH"},
    {"", "ZZ", "", "Z"}, {"", "Z", "", "Z"},
};
// clang-format on

bool isLetter(char c) { return c >= 'A' && c <= 'Z'; }
bool isVowelL(char c) { return c == 'A' || c == 'E' || c == 'I' || c == 'O' || c == 'U' || c == 'Y'; }
bool isConsL(char c) { return isLetter(c) && !isVowelL(c); }
bool isVoicedCons(char c) { return std::string("BDVGJLMNRWZ").find(c) != std::string::npos && c; }
bool isFront(char c) { return c == 'E' || c == 'I' || c == 'Y'; }

bool matchRight(const std::string& w, size_t p, const char* pat) {
    auto at = [&](size_t i) -> char { return i < w.size() ? w[i] : ' '; };
    for (const char* c = pat; *c; ++c) {
        switch (*c) {
            case ' ': if (isLetter(at(p))) return false; if (p < w.size()) ++p; break;
            case '#': if (!isVowelL(at(p))) return false; while (isVowelL(at(p))) ++p; break;
            case ':': while (isConsL(at(p))) ++p; break;
            case '^': if (!isConsL(at(p))) return false; ++p; break;
            case '.': if (!isVoicedCons(at(p))) return false; ++p; break;
            case '+': if (!isFront(at(p))) return false; ++p; break;
            case '%': {
                static const char* suf[] = {"ING", "ELY", "ER", "ES", "ED", "E"};
                bool ok = false;
                for (const char* s : suf) {
                    const size_t n = std::strlen(s);
                    if (w.compare(p, n, s) == 0) { p += n; ok = true; break; }
                }
                if (!ok) return false;
                break;
            }
            case '&':
                if (w.compare(p, 2, "CH") == 0 || w.compare(p, 2, "SH") == 0) p += 2;
                else if (std::string("SCGZXJ").find(at(p)) != std::string::npos && isLetter(at(p))) ++p;
                else return false;
                break;
            case '@':
                if (w.compare(p, 2, "TH") == 0 || w.compare(p, 2, "CH") == 0 || w.compare(p, 2, "SH") == 0) p += 2;
                else if (std::string("TSRDLZNJ").find(at(p)) != std::string::npos && isLetter(at(p))) ++p;
                else return false;
                break;
            default: if (at(p) != *c) return false; ++p; break;
        }
    }
    return true;
}

bool matchLeft(const std::string& w, long p, const char* pat) {  // p: index of the char just left of the match
    auto at = [&](long i) -> char { return i >= 0 && i < long(w.size()) ? w[size_t(i)] : ' '; };
    const long n = long(std::strlen(pat));
    for (long k = n - 1; k >= 0; --k) {
        const char c = pat[k];
        switch (c) {
            case ' ': if (isLetter(at(p))) return false; if (p >= 0) --p; break;
            case '#': if (!isVowelL(at(p))) return false; while (isVowelL(at(p))) --p; break;
            case ':': while (isConsL(at(p))) --p; break;
            case '^': if (!isConsL(at(p))) return false; --p; break;
            case '.': if (!isVoicedCons(at(p))) return false; --p; break;
            case '+': if (!isFront(at(p))) return false; --p; break;
            case '&':
                if (p >= 1 && (w.compare(size_t(p - 1), 2, "CH") == 0 || w.compare(size_t(p - 1), 2, "SH") == 0)) p -= 2;
                else if (std::string("SCGZXJ").find(at(p)) != std::string::npos && isLetter(at(p))) --p;
                else return false;
                break;
            case '@':
                if (p >= 1 && (w.compare(size_t(p - 1), 2, "TH") == 0 || w.compare(size_t(p - 1), 2, "CH") == 0 ||
                               w.compare(size_t(p - 1), 2, "SH") == 0)) p -= 2;
                else if (std::string("TSRDLZNJ").find(at(p)) != std::string::npos && isLetter(at(p))) --p;
                else return false;
                break;
            default: if (at(p) != c) return false; --p; break;
        }
    }
    return true;
}

std::vector<std::string> splitWs(const std::string& s) {
    std::vector<std::string> v;
    std::istringstream is(s);
    std::string t;
    while (is >> t) v.push_back(t);
    return v;
}

std::string lettersToSound(const std::string& word) {
    const std::string w = " " + word + " ";
    std::string out;
    size_t i = 1;
    while (i < w.size() - 1) {
        bool done = false;
        for (const auto& r : kRules) {
            if (r.match[0] != w[i]) continue;
            const size_t n = std::strlen(r.match);
            if (w.compare(i, n, r.match) != 0) continue;
            if (!matchLeft(w, long(i) - 1, r.left) || !matchRight(w, i + n, r.right)) continue;
            if (*r.out) { if (!out.empty()) out += ' '; out += r.out; }
            i += n;
            done = true;
            break;
        }
        if (!done) ++i;  // a letter no rule knows (shouldn't happen for A..Z)
    }
    return out;
}

/// Content words: stress the first vowel (rule output carries no stress); function words stay unstressed.
std::string addStress(const std::string& phon, bool function) {
    auto ps = splitWs(phon);
    bool stressed = false;
    for (auto& p : ps) if (!p.empty() && std::isdigit(static_cast<unsigned char>(p.back()))) stressed = true;
    std::string out;
    for (auto& p : ps) {
        if (!stressed && !function && isVowelPh(p)) { p += "1"; stressed = true; }
        if (!out.empty()) out += ' ';
        out += p;
    }
    return out;
}

std::string numberWords(long long n) {
    static const char* ones[] = {"zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine", "ten",
                                 "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen"};
    static const char* tens[] = {"", "", "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety"};
    if (n < 0) return "minus " + numberWords(-n);
    if (n < 20) return ones[n];
    if (n < 100) return std::string(tens[n / 10]) + (n % 10 ? std::string(" ") + ones[n % 10] : "");
    if (n < 1000) return std::string(ones[n / 100]) + " hundred" + (n % 100 ? " and " + numberWords(n % 100) : "");
    if (n < 1000000) return numberWords(n / 1000) + " thousand" + (n % 1000 ? " " + numberWords(n % 1000) : "");
    return numberWords(n / 1000000) + " million" + (n % 1000000 ? " " + numberWords(n % 1000000) : "");
}

std::string upper(std::string s) {
    for (auto& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string wordToPhonemes(const std::string& rawWord) {
    std::string w = upper(rawWord);
    const auto& d = dictionary();
    const bool fn = std::find(functionWords().begin(), functionWords().end(), w) != functionWords().end();
    auto it = d.find(w);
    if (it != d.end()) return addStress(it->second, fn);
    std::string bare;
    for (char c : w) if (isLetter(c)) bare += c;
    if (bare.empty()) return {};
    it = d.find(bare);
    if (it != d.end()) return addStress(it->second, false);
    // Plural / possessive of a dictionary word.
    if (bare.size() > 3 && bare.back() == 'S') {
        auto b = d.find(bare.substr(0, bare.size() - 1));
        if (b != d.end()) {
            const auto ps = splitWs(b->second);
            const std::string last = ps.empty() ? "" : ps.back();
            const bool voiceless = last == "P" || last == "T" || last == "K" || last == "F" || last == "TH";
            return addStress(b->second + (voiceless ? " S" : " Z"), false);
        }
    }
    // Spelled-out letters for all-consonant acronyms ("TB", "MPC").
    bool anyVowel = false;
    for (char c : bare) if (isVowelL(c)) anyVowel = true;
    if (!anyVowel && bare.size() <= 5) {
        static const char* names[] = {"EY1", "B IY1", "S IY1", "D IY1", "IY1", "EH1 F", "JH IY1", "EY1 CH", "AY1", "JH EY1",
                                      "K EY1", "EH1 L", "EH1 M", "EH1 N", "OW1", "P IY1", "K Y UW1", "AA1 R", "EH1 S",
                                      "T IY1", "Y UW1", "V IY1", "D AH1 B AX L Y UW", "EH1 K S", "W AY1", "Z EH1 D"};
        std::string out;
        for (char c : bare) { if (!out.empty()) out += ' '; out += names[c - 'A']; }
        return out;
    }
    return addStress(lettersToSound(bare), fn);
}

}  // namespace

std::string textToPhonemes(const std::string& text) {
    std::string out;
    auto add = [&](const std::string& s) {
        if (s.empty()) return;
        if (!out.empty()) out += ' ';
        out += s;
    };
    size_t i = 0;
    const size_t n = text.size();
    while (i < n) {
        const char c = text[i];
        if (c == '[') {  // literal phonemes
            const size_t e = text.find(']', i);
            const std::string inner = text.substr(i + 1, (e == std::string::npos ? n : e) - i - 1);
            std::string ok;
            for (auto& p : splitWs(upper(inner))) {
                std::string base = p;
                while (!base.empty() && std::isdigit(static_cast<unsigned char>(base.back()))) base.pop_back();
                if (phonemeTable().count(base) || p == "," || p == "." || p == "?" || p == "-") { if (!ok.empty()) ok += ' '; ok += p; }
            }
            add(ok);
            i = e == std::string::npos ? n : e + 1;
        } else if (std::isalpha(static_cast<unsigned char>(c)) || c == '\'') {
            size_t j = i;
            while (j < n && (std::isalpha(static_cast<unsigned char>(text[j])) || text[j] == '\'')) ++j;
            add(wordToPhonemes(text.substr(i, j - i)));
            i = j;
        } else if (std::isdigit(static_cast<unsigned char>(c))) {
            size_t j = i;
            long long v = 0;
            while (j < n && std::isdigit(static_cast<unsigned char>(text[j])) && j - i < 12) v = v * 10 + (text[j++] - '0');
            for (auto& w : splitWs(numberWords(v))) add(wordToPhonemes(w));
            i = j;
        } else {
            if (c == ',' || c == ';' || c == ':') add(",");
            else if (c == '.' || c == '!') add(".");
            else if (c == '?') add("?");
            else if (c == '-' && i + 1 < n && text[i + 1] == '-') add(",");
            ++i;
        }
    }
    // Collapse repeated pauses.
    auto ps = splitWs(out);
    std::string res;
    std::string prev;
    for (auto& p : ps) {
        const bool pause = p == "," || p == "." || p == "?";
        if (pause && (prev.empty() || prev == "," || prev == "." || prev == "?")) {
            if (!res.empty() && (p == "." || p == "?") && prev == ",") { res.resize(res.size() - 1); res += p; prev = p; }
            continue;
        }
        if (!res.empty()) res += ' ';
        res += p;
        prev = p;
    }
    while (!res.empty() && (res.back() == ',' || res.back() == ' ')) res.pop_back();
    return res;
}

// ================================================================================================================
// Phonemes → frames
// ================================================================================================================
namespace {

struct Seg {
    SpeechFrame a, b;
    bool glide = false;
    bool copyNext = false;   // aspiration / HH: take the following sound's formants
    bool pause = false;
    int frames = 1;
    int stress = -1;         // vowels: 0 / 1 / 2
    bool question = false;   // pause that ends a question
};

SpeechFrame frameFrom(const Ph& p, bool endTarget = false) {
    SpeechFrame f;
    f.f[0] = endTarget ? p.e1 : p.f1;
    f.f[1] = endTarget ? p.e2 : p.f2;
    f.f[2] = endTarget ? p.e3 : p.f3;
    f.bw[0] = p.b1; f.bw[1] = p.b2; f.bw[2] = p.b3;
    f.av = p.av; f.af = p.af; f.ah = p.ah;
    f.fricF = p.fricF; f.fricBW = p.fricBW; f.fricBypass = p.bypass;
    f.nasal = p.kind == kNasal ? 1.f : 0.f;
    return f;
}

int msToFrames(double ms) { return std::max(1, int(std::lround(ms / (SpeechTrack::kFrameSec * 1000.0)))); }

}  // namespace

SpeechTrack phonemesToTrack(const std::string& phonemes, float rate, float intonation) {
    SpeechTrack track;
    track.phonemes = phonemes;
    rate = std::clamp(rate, 0.25f, 4.f);
    const auto toks = splitWs(phonemes);
    const auto& tab = phonemeTable();

    // Parse tokens → (phoneme, stress) and pauses.
    struct Tok { std::string ph; int stress = -1; char pause = 0; };
    std::vector<Tok> ts;
    for (const auto& t : toks) {
        if (t == "," || t == "." || t == "?" || t == "-") { ts.push_back({"", -1, t[0]}); continue; }
        std::string base = t;
        int st = -1;
        if (!base.empty() && std::isdigit(static_cast<unsigned char>(base.back()))) { st = base.back() - '0'; base.pop_back(); }
        if (!tab.count(base)) continue;
        if (st < 0 && isVowelPh(base)) st = 0;
        ts.push_back({base, st, 0});
    }
    // The last vowel before each pause / the end gets phrase-final lengthening.
    std::vector<bool> finalV(ts.size(), false);
    {
        bool want = true;
        for (long i = long(ts.size()) - 1; i >= 0; --i) {
            if (ts[size_t(i)].pause && ts[size_t(i)].pause != '-') want = true;
            else if (want && isVowelPh(ts[size_t(i)].ph)) { finalV[size_t(i)] = true; want = false; }
        }
    }

    std::vector<Seg> segs;
    SpeechFrame silence;
    segs.push_back({silence, silence, false, false, true, msToFrames(30)});
    for (size_t i = 0; i < ts.size(); ++i) {
        const auto& t = ts[i];
        if (t.pause) {
            Seg s{silence, silence, false, false, true, msToFrames((t.pause == ',' ? 140.0 : t.pause == '-' ? 40.0 : 300.0) / rate)};
            s.question = t.pause == '?';
            segs.push_back(s);
            continue;
        }
        const Ph& p = tab.at(t.ph);
        const bool prevCons = i > 0 && !ts[i - 1].pause && !isVowelPh(ts[i - 1].ph);
        const bool nextCons = i + 1 < ts.size() && !ts[i + 1].pause && !isVowelPh(ts[i + 1].ph);
        const bool nextSonorant = i + 1 < ts.size() && !ts[i + 1].pause &&
                                  (isVowelPh(ts[i + 1].ph) || tab.at(ts[i + 1].ph).kind == kApprox);
        double dur = p.dur;
        if (p.kind == kVowel || p.kind == kDiph) {
            if (t.stress == 0) dur *= t.ph == "AX" ? 0.9 : 0.65;
            else if (t.stress == 1) dur *= 1.15;
            if (finalV[i]) dur *= 1.4;
        } else if (prevCons || nextCons) {
            dur *= 0.8;
        }
        dur /= rate;
        if (p.kind == kStop || p.kind == kAffric) {
            // closure → burst → (aspiration) — affricates continue into their fricative.
            SpeechFrame cl = frameFrom(p);
            cl.av = p.voiced ? 0.12f : 0.f;
            cl.f[0] = p.voiced ? 200.f : cl.f[0];
            segs.push_back({cl, cl, false, false, false, msToFrames(dur * 0.55)});
            SpeechFrame bu = frameFrom(p);
            bu.af = p.voiced ? 0.6f : 0.9f;
            bu.fricF = p.burstF;
            bu.fricBW = p.burstF * 0.8f;
            bu.fricBypass = p.burstBypass;
            bu.av = p.voiced ? 0.3f : 0.f;
            segs.push_back({bu, bu, false, false, false, msToFrames(10)});
            if (p.kind == kAffric) {
                const Ph& fr = tab.at(p.voiced ? "ZH" : "SH");
                SpeechFrame f = frameFrom(fr);
                segs.push_back({f, f, false, false, false, msToFrames((p.voiced ? 55.0 : 75.0) / rate)});
            } else if (!p.voiced && nextSonorant) {
                SpeechFrame as = frameFrom(p);
                as.av = 0; as.af = 0.05f; as.ah = 0.5f;
                Seg s{as, as, false, true, false, msToFrames(40.0 / rate)};
                segs.push_back(s);
            } else if (!p.voiced) {
                SpeechFrame as = frameFrom(p);
                as.av = 0; as.af = 0.1f; as.ah = 0.25f;
                segs.push_back({as, as, false, false, false, msToFrames(20.0 / rate)});
            }
            continue;
        }
        Seg s{frameFrom(p), frameFrom(p, p.kind == kDiph), p.kind == kDiph, p.kind == kAsp, false, msToFrames(dur)};
        s.stress = t.stress;
        segs.push_back(s);
    }
    segs.push_back({silence, silence, false, false, true, msToFrames(60)});

    // Aspiration / HH take the formants of the next sound; pauses hold their neighbours' (no formant sweeps in silence).
    for (size_t i = 0; i < segs.size(); ++i) {
        if (!segs[i].copyNext) continue;
        for (size_t j = i + 1; j < segs.size(); ++j)
            if (!segs[j].pause) {
                for (int k = 0; k < 3; ++k) { segs[i].a.f[k] = segs[i].b.f[k] = segs[j].a.f[k]; segs[i].a.bw[k] = segs[i].b.bw[k] = segs[j].a.bw[k] * 1.6f; }
                break;
            }
    }
    for (size_t i = 0; i < segs.size(); ++i) {
        if (!segs[i].pause) continue;
        const Seg* nb = nullptr;
        if (i > 0 && !segs[i - 1].pause) nb = &segs[i - 1];
        else for (size_t j = i + 1; j < segs.size(); ++j) if (!segs[j].pause) { nb = &segs[j]; break; }
        if (!nb) continue;
        for (int k = 0; k < 3; ++k) { segs[i].a.f[k] = segs[i].b.f[k] = nb->b.f[k]; segs[i].a.bw[k] = segs[i].b.bw[k] = nb->b.bw[k]; }
    }

    // Expand to frames.
    std::vector<SpeechFrame>& fr = track.frames;
    std::vector<float> accent;
    std::vector<int> phraseId;
    std::vector<bool> questionPhrase;
    int phrase = 0;
    questionPhrase.push_back(false);
    for (const auto& s : segs) {
        if (s.pause && s.frames > msToFrames(100) && !fr.empty()) {
            questionPhrase.back() = questionPhrase.back() || s.question;
            ++phrase;
            questionPhrase.push_back(false);
        }
        for (int k = 0; k < s.frames; ++k) {
            const float x = s.frames > 1 ? float(k) / float(s.frames - 1) : 0.f;
            SpeechFrame f = s.a;
            if (s.glide) {
                const float e = x * x * (3 - 2 * x);
                for (int j = 0; j < 3; ++j) f.f[j] = s.a.f[j] + (s.b.f[j] - s.a.f[j]) * e;
            }
            fr.push_back(f);
            accent.push_back(s.stress == 1 ? float(std::sin(kPiD * std::min(1.0, x * 1.3))) * 0.14f
                             : s.stress == 2 ? float(std::sin(kPiD * x)) * 0.06f : 0.f);
            phraseId.push_back(phrase);
        }
    }

    // Coarticulation: smooth formants (~±20 ms) and amplitudes (±5 ms).
    auto smooth = [&](auto get, int radius) {
        const size_t n = fr.size();
        std::vector<float> v(n), o(n);
        for (size_t i = 0; i < n; ++i) v[i] = get(fr[i]);
        for (size_t i = 0; i < n; ++i) {
            double s = 0, w = 0;
            for (int k = -radius; k <= radius; ++k) {
                const long j = long(i) + k;
                if (j < 0 || j >= long(n)) continue;
                const double wt = radius + 1 - std::abs(k);
                s += v[size_t(j)] * wt;
                w += wt;
            }
            o[i] = float(s / w);
        }
        for (size_t i = 0; i < n; ++i) get(fr[i]) = o[i];
    };
    for (int j = 0; j < 3; ++j) {
        smooth([j](SpeechFrame& f) -> float& { return f.f[j]; }, 4);
        smooth([j](SpeechFrame& f) -> float& { return f.bw[j]; }, 3);
    }
    smooth([](SpeechFrame& f) -> float& { return f.av; }, 1);
    smooth([](SpeechFrame& f) -> float& { return f.ah; }, 1);
    smooth([](SpeechFrame& f) -> float& { return f.nasal; }, 2);

    // Melody: declination per phrase, accents on stressed vowels, a rise at the end of questions.
    std::vector<size_t> pStart(size_t(phrase) + 2, fr.size()), pEnd(size_t(phrase) + 2, 0);
    for (size_t i = 0; i < fr.size(); ++i) {
        const size_t p = size_t(phraseId[i]);
        pStart[p] = std::min(pStart[p], i);
        pEnd[p] = std::max(pEnd[p], i);
    }
    float acc = 0;
    for (size_t i = 0; i < fr.size(); ++i) {
        const size_t p = size_t(phraseId[i]);
        const double len = std::max<double>(1, double(pEnd[p] - pStart[p]));
        const double x = double(i - pStart[p]) / len;
        acc = std::max(accent[i], acc * 0.985f);  // accents decay slowly into the next syllables
        double f0 = 1.08 - 0.2 * x + acc;
        if (p < questionPhrase.size() && questionPhrase[p] && x > 0.75) f0 += (x - 0.75) / 0.25 * 0.35;
        fr[i].f0 = float(1.0 + (f0 - 1.0) * intonation);
    }
    return track;
}

// ================================================================================================================
// The synth
// ================================================================================================================
namespace {

struct Reson {
    double a = 1, b = 0, c = 0, y1 = 0, y2 = 0;
    void set(double f, double bw, double sr) {
        f = std::min(f, sr * 0.45);
        const double r = std::exp(-kPiD * bw / sr);
        c = -r * r;
        b = 2 * r * std::cos(2 * kPiD * f / sr);
        a = 1 - b - c;
    }
    double tick(double x) { const double y = a * x + b * y1 + c * y2; y2 = y1; y1 = y; return y; }
};
struct AntiReson {
    double a = 1, b = 0, c = 0, x1 = 0, x2 = 0;
    void set(double f, double bw, double sr) {
        Reson r;
        r.set(f, bw, sr);
        a = 1 / r.a; b = -r.b / r.a; c = -r.c / r.a;
    }
    double tick(double x) { const double y = a * x + b * x1 + c * x2; x2 = x1; x1 = x; return y; }
};
struct BandPass {  // RBJ, 0 dB peak
    double b0 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    void set(double f, double q, double sr) {
        f = std::min(f, sr * 0.45);
        const double w = 2 * kPiD * f / sr, al = std::sin(w) / (2 * std::max(0.1, q)), a0 = 1 + al;
        b0 = al / a0; b2 = -al / a0; a1 = -2 * std::cos(w) / a0; a2 = (1 - al) / a0;
    }
    double tick(double x) {
        const double y = b0 * x + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x; y2 = y1; y1 = y;
        return y;
    }
};

struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed) : s(seed ? seed : 0x9e3779b9u) {}
    float next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return float(s) / 2147483648.f - 1.f; }
};

SpeechFrame lerp(const SpeechFrame& a, const SpeechFrame& b, float t) {
    SpeechFrame f;
    for (int i = 0; i < 5; ++i) { f.f[i] = a.f[i] + (b.f[i] - a.f[i]) * t; f.bw[i] = a.bw[i] + (b.bw[i] - a.bw[i]) * t; }
    f.av = a.av + (b.av - a.av) * t;
    f.af = a.af + (b.af - a.af) * t;
    f.ah = a.ah + (b.ah - a.ah) * t;
    f.fricF = a.fricF + (b.fricF - a.fricF) * t;
    f.fricBW = a.fricBW + (b.fricBW - a.fricBW) * t;
    f.fricBypass = a.fricBypass + (b.fricBypass - a.fricBypass) * t;
    f.nasal = a.nasal + (b.nasal - a.nasal) * t;
    f.f0 = a.f0 + (b.f0 - a.f0) * t;
    return f;
}

/// Vocal tract: nasal pole/zero + 5 cascade formants, parallel frication. Shared by offline render and live talkbox.
struct Tract {
    double sr = 44100;
    Reson R[5], nasP;
    AntiReson nasZ;
    BandPass fric;
    SpeechFrame cur;
    Rng rng{1};
    double noiseLp = 0;
    void setFrame(const SpeechFrame& f, float scale) {
        cur = f;
        const double bs = std::sqrt(scale);
        for (int i = 0; i < 5; ++i) R[i].set(f.f[i] * scale, f.bw[i] * bs, sr);
        nasP.set(270 * scale, 100, sr);
        nasZ.set((270 + 180 * f.nasal) * scale, 100, sr);
        fric.set(f.fricF * std::min(1.3f, scale), std::max(0.5f, f.fricF / std::max(100.f, f.fricBW)), sr);
    }
    float noise() {
        const double n = rng.next();
        noiseLp = noiseLp * 0.3 + n * 0.7;  // tame the very top
        return float(noiseLp);
    }
    /// voiced: excitation for the voiced path (already gated by the caller); n: a noise sample.
    double tick(double voiced, double n, float consonants = 1.f) {
        double x = voiced + cur.ah * n * 0.35 * consonants;
        x = nasZ.tick(nasP.tick(x));
        for (auto& r : R) x = r.tick(x);
        const double fr = cur.af * consonants * (fric.tick(n) * (1 - cur.fricBypass) * 3.5 + n * cur.fricBypass * 0.6);
        return x + fr;
    }
};

struct Glottis {
    double phase = 0, periodMul = 1, tiltY = 0;
    float tick(double f0, double sr, const SpeechVoice& v, Rng& rng, double& breathGate) {
        phase += f0 * periodMul / sr;
        if (phase >= 1) {
            phase -= std::floor(phase);
            periodMul = 1 + v.jitter * rng.next();
        }
        double s = 0;
        const double p = phase;
        switch (v.source) {
            case SpeechVoice::Source::Glottal: {
                const double oq = 0.6;
                if (p < oq) { const double x = p / oq; s = (2 * x - 3 * x * x) * 2.0; }
                breathGate = p < oq ? 1.0 : 0.3;
                break;
            }
            case SpeechVoice::Source::Saw: s = 1 - 2 * p; breathGate = 1; break;
            case SpeechVoice::Source::Square: s = p < 0.5 ? 0.7 : -0.7; breathGate = 1; break;
            case SpeechVoice::Source::Buzz: s = p < 0.12 ? 1.6 : -0.22; breathGate = 1; break;
            case SpeechVoice::Source::Noise: s = 0; breathGate = 1; break;
        }
        tiltY = tiltY * v.tilt * 0.9 + s * (1 - v.tilt * 0.9);
        return float(tiltY);
    }
};

AudioBuffer renderPartMono(const SpeechTrack& t, const SpeechOptions& o, const SpeechPart& part, const SpeechVoice& v,
                           const std::vector<float>* carrier, uint32_t seed) {
    const double sr = o.sampleRate;
    const size_t frameLen = size_t(SpeechTrack::kFrameSec * sr);
    const size_t n = t.frames.size() * frameLen;
    AudioBuffer out(1, n, sr);
    if (t.frames.empty()) return out;
    Tract tr;
    tr.sr = sr;
    tr.rng = Rng(seed * 2654435761u + 7);
    Glottis g;
    g.phase = (seed % 97) / 97.0;
    const float scale = v.formantScale * part.formantShift * o.formantShift;
    double base = o.note >= 0 ? 440.0 * std::pow(2.0, (o.note - 69) / 12.0) : v.f0;
    base *= std::pow(2.0, (o.pitchSemis + part.semitones + part.detuneCents / 100.0) / 12.0);
    const float inton = o.note >= 0 ? 0.f : v.intonation * o.intonation;
    const bool ext = carrier && !carrier->empty() && o.excitation == SpeechOptions::Excitation::Talkbox;
    double env = 1e-3, pre = 0;
    const double envRel = std::exp(-1.0 / (0.06 * sr));
    const float cons = ext ? o.consonants : 1.f;
    constexpr size_t kUpdate = 8;
    auto& x = out.data[0];
    for (size_t i = 0; i < n; ++i) {
        if (i % kUpdate == 0) {
            const double fpos = double(i) / double(frameLen);
            const size_t fi = std::min(t.frames.size() - 1, size_t(fpos));
            const size_t fj = std::min(t.frames.size() - 1, fi + 1);
            tr.setFrame(lerp(t.frames[fi], t.frames[fj], float(fpos - double(fi))), scale);
        }
        const double tsec = double(i) / sr;
        double f0 = base * (1.0 + (tr.cur.f0 - 1.0) * inton);
        if (v.vibratoDepth > 0) f0 *= std::pow(2.0, v.vibratoDepth * std::sin(2 * kPiD * v.vibratoRate * tsec) / 12.0);
        if (v.pitchQuantize > 0) {
            const double semis = 12.0 * std::log2(f0 / 440.0);
            f0 = 440.0 * std::pow(2.0, std::round(semis) / 12.0);
        }
        const float nz = tr.noise();
        double voiced;
        if (ext) {
            const float c = (*carrier)[i % carrier->size()];
            const double e = c - 0.6 * pre;  // pre-emphasis: talkboxes like bright carriers
            pre = c;
            env = std::max(std::fabs(e), env * envRel);
            voiced = e / (env + 1e-4) * 0.5 * tr.cur.av;
        } else {
            double gate = 1;
            const float s = g.tick(f0, sr, v, tr.rng, gate);
            const double br = v.source == SpeechVoice::Source::Noise ? 1.0 : v.breath;
            voiced = tr.cur.av * (s + nz * br * gate * (v.source == SpeechVoice::Source::Noise ? 0.6 : 1.0));
        }
        x[i] = float(tr.tick(voiced, nz, cons));
    }
    return out;
}

}  // namespace

AudioBuffer vocode(const AudioBuffer& modulator, const AudioBuffer& carrier, int bands, float sibilance) {
    if (modulator.empty() || carrier.empty()) return modulator;
    const double sr = modulator.sampleRate;
    const auto m = modulator.mono();
    const auto c = carrier.mono();
    const size_t n = m.size();
    AudioBuffer out(1, n, sr);
    bands = std::clamp(bands, 4, 40);
    const double lo = 80, hi = std::min(11000.0, sr * 0.45);
    const double att = std::exp(-1.0 / (0.002 * sr)), rel = std::exp(-1.0 / (0.02 * sr));
    const double crel = std::exp(-1.0 / (0.05 * sr));
    for (int b = 0; b < bands; ++b) {
        const double fc = lo * std::pow(hi / lo, (b + 0.5) / bands);
        const double q = 1.0 / (std::pow(hi / lo, 1.0 / bands) - 1.0) * 1.2;
        BandPass m1, m2, c1, c2;
        m1.set(fc, q, sr); m2.set(fc, q, sr); c1.set(fc, q, sr); c2.set(fc, q, sr);
        double em = 0, ec = 1e-4;
        for (size_t i = 0; i < n; ++i) {
            const double mb = m2.tick(m1.tick(m[i]));
            const double cb = c2.tick(c1.tick(c[i % c.size()]));
            const double am = std::fabs(mb), ac = std::fabs(cb);
            em = am > em ? att * em + (1 - att) * am : rel * em + (1 - rel) * am;
            ec = std::max(ac, ec * crel);
            out.data[0][i] += float(cb / (ec + 1e-4) * em);
        }
    }
    if (sibilance > 0) {  // the modulator's own top end carries the S / T / SH
        BandPass hp1, hp2;
        hp1.set(7000, 0.7, sr); hp2.set(7000, 0.7, sr);
        for (size_t i = 0; i < n; ++i) out.data[0][i] += float(hp2.tick(hp1.tick(m[i])) * sibilance);
    }
    return out;
}

AudioBuffer renderSpeech(const SpeechTrack& t, const SpeechOptions& o) {
    const auto& voices = speechVoices();
    AudioBuffer mix(2, 0, o.sampleRate);
    if (t.frames.empty() || o.parts.empty()) return mix;
    std::vector<float> car;
    if (o.carrier && !o.carrier->empty() && o.excitation != SpeechOptions::Excitation::Internal) {
        AudioBuffer c = o.carrier->sampleRate != o.sampleRate ? dsp::resample(*o.carrier, o.sampleRate) : *o.carrier;
        car = c.mono();
    }
    size_t maxDelay = 0;
    for (const auto& p : o.parts) maxDelay = std::max(maxDelay, size_t(std::max(0.f, p.delayMs) * 0.001 * o.sampleRate));
    const size_t len = t.frames.size() * size_t(SpeechTrack::kFrameSec * o.sampleRate) + maxDelay;
    mix.resizeFrames(len);
    uint32_t seed = o.seed;
    const bool vocoder = o.excitation == SpeechOptions::Excitation::Vocoder && !car.empty();
    for (const auto& part : o.parts) {
        if (part.level <= 0) continue;
        const SpeechVoice& v = voices[size_t(std::clamp(part.voice, 0, int(voices.size()) - 1))];
        AudioBuffer mono = renderPartMono(t, o, part, v, car.empty() ? nullptr : &car, ++seed);
        if (vocoder) {
            // Each part's pitch moves the carrier like a harmoniser: resample the carrier by the part's interval.
            AudioBuffer cb(1, 0, o.sampleRate);
            cb.data[0] = car;
            const double ratio = std::pow(2.0, (part.semitones + part.detuneCents / 100.0) / 12.0);
            if (std::fabs(ratio - 1) > 1e-4) cb = dsp::resampleVariable(cb, o.sampleRate, [ratio](size_t) { return ratio; });
            mono = vocode(mono, cb, 24, 0.5f * o.consonants);
        }
        const size_t d = size_t(std::max(0.f, part.delayMs) * 0.001 * o.sampleRate);
        // Equalise parts before mixing so the level knob means the same thing for every voice.
        const float r = mono.rms();
        const float g = r > 1e-9f ? 0.1f / r * part.level : 0.f;
        const double pan = std::clamp(part.pan, -1.f, 1.f);
        const float gl = float(std::cos((pan + 1) * kPiD / 4)) * g, gr = float(std::sin((pan + 1) * kPiD / 4)) * g;
        for (size_t i = 0; i < mono.frames() && i + d < len; ++i) {
            mix.data[0][i + d] += mono.data[0][i] * gl;
            mix.data[1][i + d] += mono.data[0][i] * gr;
        }
    }
    // Gentle DC block.
    for (auto& ch : mix.data) {
        double x1 = 0, y1 = 0;
        for (auto& s : ch) { const double y = s - x1 + 0.995 * y1; x1 = s; y1 = y; s = float(y); }
    }
    if (o.trim) {
        mix = trimSpeech(mix, -50.f);
        dsp::normalizePeak(mix, -1.f);
    }
    return mix;
}

AudioBuffer renderHostCarrier(IInstrumentHost& host, const std::vector<int>& notes, double seconds, double sampleRate, int velocity) {
    const int block = 512;
    host.prepare(sampleRate, block);
    host.reset();
    const int ch = std::max(1, host.outputChannels());
    const size_t lat = size_t(std::max(0, host.latencySamples()));
    const size_t total = size_t(seconds * sampleRate) + lat;
    AudioBuffer out(ch, total, sampleRate);
    std::vector<std::vector<float>> buf(static_cast<size_t>(ch), std::vector<float>(static_cast<size_t>(block)));
    std::vector<float*> ptrs(static_cast<size_t>(ch));
    for (size_t pos = 0; pos < total; pos += size_t(block)) {
        const int nf = int(std::min<size_t>(size_t(block), total - pos));
        std::vector<MidiMsg> ev;
        if (pos == 0)
            for (int nn : notes) ev.push_back({0, 0x90, uint8_t(std::clamp(nn, 0, 127)), uint8_t(std::clamp(velocity, 1, 127))});
        for (int c = 0; c < ch; ++c) { std::fill(buf[size_t(c)].begin(), buf[size_t(c)].end(), 0.f); ptrs[size_t(c)] = buf[size_t(c)].data(); }
        host.process(ptrs.data(), nf, ev);
        for (int c = 0; c < ch; ++c) std::copy(buf[size_t(c)].begin(), buf[size_t(c)].begin() + nf, out.data[size_t(c)].begin() + long(pos));
    }
    std::vector<MidiMsg> off;
    for (int nn : notes) off.push_back({0, 0x80, uint8_t(std::clamp(nn, 0, 127)), 0});
    for (int c = 0; c < ch; ++c) ptrs[size_t(c)] = buf[size_t(c)].data();
    host.process(ptrs.data(), block, off);
    host.reset();
    return lat ? out.region(lat, total) : out;
}

// ================================================================================================================
// Live talkbox
// ================================================================================================================
struct LiveTalkbox::Impl {
    Tract tract;
    double env = 1e-3, pre = 0, envRel = 0.9997;
    double gain = 0.1;
    size_t lastVoiced = 0;
    const SpeechTrack* lastTrack = nullptr;
};

LiveTalkbox::LiveTalkbox() : impl_(std::make_unique<Impl>()) {}
LiveTalkbox::~LiveTalkbox() = default;

void LiveTalkbox::prepare(double sampleRate) {
    impl_->tract = Tract{};
    impl_->tract.sr = sampleRate;
    impl_->envRel = std::exp(-1.0 / (0.06 * sampleRate));
}

void LiveTalkbox::setTrack(std::shared_ptr<const SpeechTrack> t) {
    track_ = std::move(t);
    pos_ = 0;
    playing_ = false;
}

void LiveTalkbox::trigger() {
    pos_ = 0;
    playing_ = true;
}

void LiveTalkbox::process(float* x, int n) {
    if (!track_ || track_->frames.empty() || n <= 0) return;
    auto& im = *impl_;
    const auto& fr = track_->frames;
    if (im.lastTrack != track_.get()) {  // the frame to hold once the words are over: the last open vowel
        im.lastTrack = track_.get();
        im.lastVoiced = 0;
        for (size_t i = fr.size(); i-- > 0;) if (fr[i].av > 0.5f && fr[i].af < 0.1f) { im.lastVoiced = i; break; }
    }
    const double sr = im.tract.sr;
    const double frameLen = SpeechTrack::kFrameSec * sr;
    double inE = 0, outE = 0;
    for (int i = 0; i < n; ++i) {
        if (i % 8 == 0) {
            double fpos = pos_ / frameLen;
            SpeechFrame f;
            if (!playing_) f = fr[im.lastVoiced];
            else if (fpos >= double(fr.size() - 1)) {
                if (loop_) { pos_ = 0; fpos = 0; f = fr[0]; }
                else { playing_ = false; f = fr[im.lastVoiced]; }
                if (!holdLastFrame && !playing_) f.av = 0;
            } else {
                const size_t fi = size_t(fpos);
                f = lerp(fr[fi], fr[std::min(fr.size() - 1, fi + 1)], float(fpos - double(fi)));
            }
            im.tract.setFrame(f, formantShift_);
        }
        const float dry = x[i];
        const double e = dry - 0.6 * im.pre;
        im.pre = dry;
        im.env = std::max(std::fabs(e), im.env * im.envRel);
        const double voiced = e / (im.env + 1e-4) * 0.5 * im.tract.cur.av;
        const float nz = im.tract.noise();
        // Consonant noise follows the carrier's level, so nothing hisses while the instrument is silent.
        const double y = im.tract.tick(voiced, nz * std::min(1.0, im.env * 4.0), 0.8f);
        const double wet = y * im.gain;
        inE += double(dry) * dry;
        outE += wet * wet;
        x[i] = float(dry * (1 - mix_) + std::tanh(wet) * mix_);
        if (playing_) pos_ += 1;
    }
    // Slow automatic gain so the talkbox sits at the instrument's level.
    if (outE > 1e-12 && inE > 1e-12) {
        const double want = im.gain * std::sqrt(inE / outE);
        im.gain = std::clamp(im.gain * 0.9 + want * 0.1, 1e-4, 50.0);
    }
}

// ================================================================================================================
// Voices, ensembles, tags
// ================================================================================================================
const std::vector<SpeechVoice>& speechVoices() {
    using S = SpeechVoice::Source;
    static const std::vector<SpeechVoice> v = [] {
        std::vector<SpeechVoice> r;
        auto add = [&](const char* id, const char* name, float f0, float fs, S src, float breath, float tilt, float vibD, float vibR,
                       float jitter, float inton, float quant = 0) {
            SpeechVoice x;
            x.id = id; x.name = name; x.f0 = f0; x.formantScale = fs; x.source = src; x.breath = breath; x.tilt = tilt;
            x.vibratoDepth = vibD; x.vibratoRate = vibR; x.jitter = jitter; x.intonation = inton; x.pitchQuantize = quant;
            r.push_back(x);
        };
        add("male", "Male", 110, 1.0f, S::Glottal, 0.04f, 0.35f, 0, 5.5f, 0.008f, 1);
        add("female", "Female", 205, 1.17f, S::Glottal, 0.08f, 0.4f, 0, 5.5f, 0.008f, 1.2f);
        add("child", "Child", 285, 1.3f, S::Glottal, 0.06f, 0.35f, 0, 5.5f, 0.01f, 1.3f);
        add("deep", "Deep", 78, 0.88f, S::Glottal, 0.03f, 0.45f, 0, 5.5f, 0.008f, 0.8f);
        add("giant", "Giant", 52, 0.76f, S::Glottal, 0.05f, 0.5f, 0, 5.5f, 0.012f, 0.6f);
        add("elder", "Elder", 125, 0.97f, S::Glottal, 0.12f, 0.45f, 0.35f, 6.2f, 0.03f, 1.1f);
        add("breathy", "Breathy", 190, 1.15f, S::Glottal, 0.45f, 0.55f, 0, 5.5f, 0.01f, 1.1f);
        add("whisper", "Whisper", 150, 1.08f, S::Noise, 1.0f, 0.2f, 0, 5.5f, 0, 0);
        add("robot", "Robot", 100, 1.0f, S::Square, 0, 0.1f, 0, 5.5f, 0, 0);
        add("android", "Android", 130, 1.1f, S::Saw, 0.02f, 0.15f, 0, 5.5f, 0, 0.4f, 1);
        add("chip", "Chip (Speak & Spell)", 140, 1.05f, S::Buzz, 0, 0.05f, 0, 5.5f, 0, 0.6f, 1);
        add("singer", "Singer", 175, 1.12f, S::Glottal, 0.05f, 0.3f, 0.3f, 5.3f, 0.005f, 0.5f);
        add("choirboy", "Choirboy", 260, 1.28f, S::Glottal, 0.1f, 0.35f, 0.25f, 5.0f, 0.005f, 0.4f);
        add("alien", "Alien", 190, 1.45f, S::Saw, 0.05f, 0.2f, 1.2f, 9.0f, 0.004f, 1.5f);
        add("demon", "Demon", 46, 0.68f, S::Saw, 0.25f, 0.55f, 0, 5.5f, 0.04f, 0.5f);
        add("sawvox", "Saw Synth", 110, 1.0f, S::Saw, 0, 0.2f, 0, 5.5f, 0, 0);
        return r;
    }();
    return v;
}

int findSpeechVoice(const std::string& id) {
    const auto& v = speechVoices();
    for (size_t i = 0; i < v.size(); ++i) if (v[i].id == id) return int(i);
    return -1;
}

const std::vector<SpeechEnsemble>& speechEnsembles() {
    static const std::vector<SpeechEnsemble> e = [] {
        auto P = [](int voice, float semis, float pan, float level = 1, float delay = 0, float cents = 0, float fs = 1) {
            SpeechPart p;
            p.voice = voice; p.semitones = semis; p.pan = pan; p.level = level; p.delayMs = delay; p.detuneCents = cents; p.formantShift = fs;
            return p;
        };
        const int fem = findSpeechVoice("female"), male = findSpeechVoice("male"), child = findSpeechVoice("child"),
                  robot = findSpeechVoice("robot"), deep = findSpeechVoice("deep");
        std::vector<SpeechEnsemble> r;
        r.push_back({"solo", "Solo", {P(-1, 0, 0)}});
        r.push_back({"double", "Double track", {P(-1, 0, -0.35f, 1, 0, -6), P(-1, 0, 0.35f, 0.9f, 18, 7, 1.02f)}});
        r.push_back({"unison", "Unison x4", {P(-1, 0, -0.7f, 1, 0, -12), P(-1, 0, -0.25f, 0.9f, 11, 5, 0.98f),
                                             P(-1, 0, 0.25f, 0.9f, 23, -4, 1.03f), P(-1, 0, 0.7f, 1, 31, 11, 1.01f)}});
        r.push_back({"octaves", "Octaves", {P(-1, 0, -0.3f), P(-1, 12, 0.3f, 0.7f, 0, 0, 1.08f)}});
        r.push_back({"suboct", "Sub octave", {P(-1, 0, 0), P(-1, -12, 0, 0.8f, 0, 0, 0.9f)}});
        r.push_back({"power", "Power (1-5-8)", {P(-1, 0, 0), P(-1, 7, -0.5f, 0.8f), P(-1, 12, 0.5f, 0.7f)}});
        r.push_back({"major", "Major chord", {P(-1, 0, 0), P(-1, 4, -0.5f, 0.8f), P(-1, 7, 0.5f, 0.8f)}});
        r.push_back({"minor", "Minor chord", {P(-1, 0, 0), P(-1, 3, -0.5f, 0.8f), P(-1, 7, 0.5f, 0.8f)}});
        r.push_back({"min7", "Minor 7th", {P(-1, 0, 0), P(-1, 3, -0.6f, 0.75f), P(-1, 7, 0.6f, 0.75f), P(-1, 10, 0, 0.6f)}});
        r.push_back({"duet", "Duet (male + female)", {P(male, 0, -0.5f), P(fem, 12, 0.5f, 0.9f)}});
        r.push_back({"choir", "Choir", {P(deep, -12, -0.2f, 0.7f, 6), P(male, 0, -0.6f, 0.9f, 0, -5), P(male, 7, 0.6f, 0.8f, 12, 4),
                                        P(fem, 12, -0.4f, 0.8f, 8, 3), P(child, 19, 0.4f, 0.6f, 15, -3)}});
        r.push_back({"robots", "Robot army", {P(robot, 0, -0.8f, 1, 0, 0, 0.9f), P(robot, 0, -0.3f, 1, 9, 0, 1.0f),
                                              P(robot, 12, 0.3f, 0.8f, 17, 0, 1.15f), P(robot, -12, 0.8f, 0.8f, 26, 0, 0.8f)}});
        return r;
    }();
    return e;
}

std::vector<std::string> speechTags(const std::string& text, const std::string& voice, const std::string& ensemble,
                                    const std::string& excitation) {
    std::vector<std::string> t{"speech", "vox", "text: " + text, "voice: " + voice};
    if (!ensemble.empty()) t.push_back("ensemble: " + ensemble);
    if (!excitation.empty()) t.push_back("source: " + excitation);
    return t;
}

}  // namespace maxdesk
