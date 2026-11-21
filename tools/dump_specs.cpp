// Prints every engine's parameter list and factory presets as JSON (input for tools/gen_presets.py).
#include "maxdesk/synth.hpp"
#include <cstdio>
using namespace maxdesk::synth;
int main(){ nlohmann::ordered_json out=nlohmann::ordered_json::object();
 for(auto&e: engines()){ auto& o=out[e.label]; o["kind"]=e.kind; o["n"]=e.params.size();
  for(auto&p:e.params){ o["ids"].push_back(p.id); o["kinds"].push_back(std::string(1,p.kind)); o["min"].push_back(p.min); o["max"].push_back(p.max);} 
  for(size_t i=0;i<e.presets.size();++i){ o["presets"].push_back({{"name",e.presets[i].name},{"group",e.presets[i].group},{"v",presetPatch(e,int(i))}});} }
 printf("%s\n", out.dump().c_str()); }
