"""Native smoke test of the production catalogue, persisted settings and SD filtering.
Uses real ArduinoJson and the production headers; only HalStorage is stubbed.
"""
import argparse,subprocess,tempfile,os
from pathlib import Path
p=argparse.ArgumentParser()
p.add_argument("--arduinojson",type=Path,required=True)
p.add_argument("--cxx",default="g++")
a=p.parse_args()
repo=Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory() as d:
 t=Path(d)
 (t/"HalStorage.h").write_text('''#pragma once
#include <set>
#include <string>
struct FakeStorage {
 std::set<std::string> files;
 bool exists(const char* path) { return files.count(path)!=0; }
};
inline FakeStorage Storage;
''')
 (t/"test.cpp").write_text('''#include "VttsVoiceCatalog.h"
#include <cassert>
#include <cstring>
#include <iostream>
using namespace readaloud;
int main() {
 assert(ReadAloudSettings{}.voiceChoice==VoiceChoice::Emma);
 const char* names[]={"Emma","Sofia","Isabella","Maya","Hana","Lily"};
 const uint8_t legacy[]={1,5,10,7,8,12};
 assert(VOICE_COUNT==6);
 for(unsigned i=0;i<VOICE_COUNT;++i){
  auto choice=VOICE_CHOICES[i];auto id=voiceForChoice(choice);
  assert(static_cast<unsigned>(id)==i && !strcmp(choiceLabel(choice),names[i]));
  assert(voicePath(id)==std::string("/.voices/")+names[i]+".vtts");
  assert(normalizeVoiceChoice(legacy[i])==choice);
  ReadAloudSettings s; s.voiceChoice=choice;
  JsonDocument doc; writeJson(s,doc); assert(doc["readAloud"]["size"].as<int>()==1);
  ReadAloudSettings read; readJson(read,doc.as<JsonVariantConst>()); assert(read==s);
  Storage.files.insert(voicePath(id));
 }
 for(int value: {0,2,3,4,6,9,11,255}) assert(normalizeVoiceChoice(value)==VoiceChoice::Emma);
 JsonDocument old; deserializeJson(old,R"({"readAloud":{"voice":5,"size":0}})");
 ReadAloudSettings saved;readJson(saved,old.as<JsonVariantConst>());assert(saved.voiceChoice==VoiceChoice::Sofia);
 assert(!voiceInstalled(VoiceId::Emma));
 assert(std::string(englishLexPath())=="/.voices/data/lex_en.bin");
 assert(std::string(voiceAuxPath(VoiceId::Hana))=="/.voices/data/ja_lex.bin");
 assert(std::string(voiceAuxPath(VoiceId::Lily))=="/.voices/data/zh_lex.bin");
 Storage.files.insert(englishLexPath()); assert(voiceInstalled(VoiceId::Emma));
 assert(!voiceInstalled(VoiceId::Hana));assert(!voiceInstalled(VoiceId::Lily));
 Storage.files.insert(voiceAuxPath(VoiceId::Hana));Storage.files.insert(voiceAuxPath(VoiceId::Lily));
 for(auto c: VOICE_CHOICES)assert(installedVoice(c)==voiceForChoice(c));
 Storage.files.erase(voicePath(VoiceId::Sofia));assert(installedVoice(VoiceChoice::Sofia)==VoiceId::Emma);
 Storage.files.erase(voicePath(VoiceId::Emma));assert(installedVoice(VoiceChoice::Emma)==VoiceId::Isabella);
 assert(saved.voiceChoice==VoiceChoice::Sofia);
 std::cout<<"PASS: six named voices, stable settings, legacy migration, missing files, dictionaries, fallback\\n";
}
''')
 out=t/("test.exe" if os.name=="nt" else "test")
 subprocess.run([a.cxx,"-std=c++20","-DCROSSPOINT_TTS=1","-Wall","-Wextra","-I"+str(t),"-I"+str(repo/"src/audio"),"-I"+str(repo/"lib/Audiobook"),"-I"+str(repo/"lib/ReadAloudText"),"-I"+str(a.arduinojson),str(t/"test.cpp"),"-o",str(out)],check=True)
 subprocess.run([str(out)],check=True)
