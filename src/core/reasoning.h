// Rasat Agent — dusunme seviyesi sozlesmesi (v0.1). Kaynak gercek: Hermes
// agent/reasoning_effort.py ve agent/reasoning_params.py (MIT, Nous Research).
#ifndef RASAT_CORE_REASONING_H
#define RASAT_CORE_REASONING_H

#include <string>
#include <vector>

#include "provider.h"

namespace rasat {

// Bu saglayici + model icin secilebilir seviyeler (sirali, dusukten yuksege; ornek
// {"low","medium","high","max"}). Bos liste: model dusunme seviyesi desteklemiyor
// (GUI listeyi devre disi birakir). "" (varsayilan) her zaman gecerlidir, listede yer almaz.
std::vector<std::string> supported_efforts(const ProviderInfo &p, const std::string &model);

// Kullanici girdisini (buyuk/kucuk harf, "yok"/"none", "orta"/"medium" vb.) kanonik
// seviyeye cevirir; desteklenmiyorsa false + Turkce hata.
bool normalize_effort(const ProviderInfo &p, const std::string &model, const std::string &input,
                      std::string &out, std::string &error);

} // namespace rasat

#endif
