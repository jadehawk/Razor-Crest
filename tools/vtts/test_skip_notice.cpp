// Standalone regression for the expanded stable voice/speed bitset.
#include "SkipNotice.h"
#include <cassert>
int main() {
  audiocore::SkipNotice note;
  for (unsigned voice=0;voice<note.MAX_VOICES;++voice) {
    for(unsigned speed=0;speed<note.MAX_SPEEDS;++speed) {
      note.endSession();
      for(unsigned t=0;t<3000;t+=1000)note.skip(t,voice,speed);
      assert(note.take(voice,speed));
      assert(!note.take(voice,speed));
    }
  }
  for (unsigned voice=0;voice<note.MAX_VOICES;++voice) {
    for(unsigned speed=0;speed<note.MAX_SPEEDS;++speed) {
      note.endSession();
      for(unsigned t=0;t<3000;t+=1000)note.skip(t,voice,speed);
      assert(!note.take(voice,speed));
    }
  }
}
