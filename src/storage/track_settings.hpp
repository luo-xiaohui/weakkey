#pragma once
#include "core/types.hpp"
#include "storage/mini_json.hpp"
#include <algorithm>

namespace weakkey::storage {
inline bool validScopedPin(std::string_view key,std::string_view value) {
  const auto first=key.find('|'),last=key.rfind('|');
  if(first==key.npos || first==last || value.size()>64) return false;
  const auto mode=key.substr(last+1);
  if(mode!="letter" && mode!="bigram")return false;
  return core::validFocus(key.substr(0,first),mode=="letter"?core::Mode::Letter:core::Mode::Bigram,value);
}
inline json::Value trackSettingsJson(const core::AppSettings& s) {
  using V=json::Value;
  V::Object prefs,manual;
  for(const auto& [key,keys]:s.manualFocusByScope) {
    V::Array clean;
    for(const auto& k:keys) if(validScopedPin(key,k) && clean.size()<4) clean.emplace_back(k);
    manual[key]=std::move(clean);
  }
  for(auto& [id,p]:s.trackPrefs) {
    const char* heat=p.heatMode==core::HeatmapMode::Latency?"lat":p.heatMode==core::HeatmapMode::ErrorRate?"err":"off";
    prefs[id]=V::Object{{"mode",core::modeToString(p.mode)},{"wordCount",p.wordCount},
      {"targetAcc",p.targetAcc},{"showKeyboard",p.showKeyboard},{"heatMode",heat},{"pacer",p.pacer},
      {"rubyLayout",p.rubyLayout},{"zhHintMode",p.zhHintMode},{"spHintMode",p.spHintMode},
      {"spKeycapHintMode",p.spKeycapHintMode},
      {"codeShiftGuide",p.codeShiftGuide},{"codeSameHandWarn",p.codeSameHandWarn},{"codeAutoSkipIndent",p.codeAutoSkipIndent}};
  }
  return V::Object{{"activeBankHash",s.activeBankHash},{"trackPrefs",prefs},{"manualFocusByScope",manual}};
}
// Preferences shared by every track, under the names the Web Edition writes.
inline json::Value portableSettingsJson(const core::AppSettings& s) {
  auto out=*trackSettingsJson(s).object();
  out["highlightFocus"]=s.highlightFocus;
  out["lookahead"]=s.lookahead;
  out["wrongCharHint"]=s.wrongCharHint;
  out["focusStrength"]=s.focusStrength;
  out["paceCaret"]=s.paceCaret;
  out["paceLock"]=s.paceLock?json::Value(*s.paceLock):json::Value{};
  out["theme"]=s.theme==core::ThemeMode::Light?"light":s.theme==core::ThemeMode::Dark?"dark":"auto";
  out["codeLenMigrated"]=s.codeLenMigrated;
  out["kbMode"]=s.kbMode==core::KeyboardDisplayMode::Hide?"hide":s.keyboardDimmed?"dim":"show";
  return out;
}
inline void readPortableSettings(core::AppSettings& s,const json::Value& root) {
  const auto flag=[&](const char* key,bool& dst){auto v=root.find(key);if(v && v->boolean()) dst=*v->boolean();};
  const auto text=[&](const char* key){auto v=root.find(key);return v && v->string()?*v->string():std::string{};};
  flag("highlightFocus",s.highlightFocus);flag("lookahead",s.lookahead);
  flag("wrongCharHint",s.wrongCharHint);flag("paceCaret",s.paceCaret);
  if(auto v=root.find("paceLock")) {
    if(v->isNull()) s.paceLock.reset();
    else if(v->integer() && *v->integer()>=15 && *v->integer()<=200) s.paceLock=static_cast<int>(*v->integer());
  }
  if(const auto level=text("focusStrength");core::isFocusStrength(level)) s.focusStrength=level;
  const auto theme=text("theme");
  if(theme=="light") s.theme=core::ThemeMode::Light;
  if(theme=="dark") s.theme=core::ThemeMode::Dark;
  if(theme=="auto") s.theme=core::ThemeMode::Auto;
  const auto keyboard=text("kbMode");
  if(keyboard=="hide" || keyboard=="show" || keyboard=="dim") {
    s.kbMode=keyboard=="hide"?core::KeyboardDisplayMode::Hide:core::KeyboardDisplayMode::Show;
    s.keyboardDimmed=keyboard=="dim";
  }
  s.codeLenMigrated=false;
  flag("codeLenMigrated",s.codeLenMigrated);
  s.migrateCodeLength();
}
inline void readTrackSettings(core::AppSettings& s,const json::Value& root) {
  if(auto v=root.find("activeBankHash");v && v->string()) s.activeBankHash=*v->string();
  if(auto m=root.find("manualFocusByScope");m && m->object()) {
    s.manualFocusByScope.clear();
    for(auto& [key,arr]:*m->object()) if(arr.array() && key.size()<=512) {
      auto& list=s.manualFocusByScope[key];
      for(auto& v:*arr.array()) if(v.string() && validScopedPin(key,*v.string()) && list.size()<4) list.push_back(*v.string());
    }
  }
  if(auto prefs=root.find("trackPrefs");prefs && prefs->object()) {
    s.trackPrefs.clear();
    for(auto id:{"en","zh","code","keys"}) {
      auto row=prefs->find(id);
      if(!row || !row->object()) continue;
      auto& p=s.prefs(id);
      auto text=[&](auto key){auto v=row->find(key);return v && v->string()?*v->string():std::string{};};
      auto flag=[&](auto key,bool& dst){auto v=row->find(key);if(v && v->boolean()) dst=*v->boolean();};
      auto number=[&](auto key,int& dst,int lo,int hi){
        auto v=row->find(key);
        if(v && v->integer() && *v->integer()>=lo && *v->integer()<=hi) dst=static_cast<int>(*v->integer());
      };
      p.mode=core::tryParseMode(text("mode")).value_or(core::Mode::Letter);
      number("wordCount",p.wordCount,10,200);
      number("targetAcc",p.targetAcc,90,99);
      flag("showKeyboard",p.showKeyboard);flag("pacer",p.pacer);
      flag("codeShiftGuide",p.codeShiftGuide);flag("codeSameHandWarn",p.codeSameHandWarn);flag("codeAutoSkipIndent",p.codeAutoSkipIndent);
      if(text("heatMode")=="lat") p.heatMode=core::HeatmapMode::Latency;
      if(text("heatMode")=="err") p.heatMode=core::HeatmapMode::ErrorRate;
      if(v3::parseRubyLayout(text("rubyLayout"))) p.rubyLayout=text("rubyLayout");
      if(v3::parseHintMode(text("zhHintMode"))) p.zhHintMode=text("zhHintMode");
      if(v3::parseHintMode(text("spHintMode"))) p.spHintMode=text("spHintMode");
      if(v3::parseHintMode(text("spKeycapHintMode"))) p.spKeycapHintMode=text("spKeycapHintMode");
    }
  }
}
}
