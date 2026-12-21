#include <HighlightLead.h>
#include <ReadAloudSpeed.h>
#include <iostream>

using audiocore::highlightLeadReady;
using readaloud::automaticMethod;
using readaloud::Method;

static_assert(automaticMethod(0.75f) == Method::Hybrid);
static_assert(automaticMethod(1.0f) == Method::Hybrid);
static_assert(automaticMethod(1.5f) == Method::Hybrid);
static_assert(automaticMethod(1.75f) == Method::Native);
static_assert(automaticMethod(2.0f) == Method::Native);

// A long unit: at most 12800 samples before the next one.
static_assert(!highlightLeadReady(0, 32000, 19199));
static_assert(highlightLeadReady(0, 32000, 19200));
static_assert(highlightLeadReady(0, 32000, 32000));
static_assert(!highlightLeadReady(0, 32000, 32001));
// A medium unit is still limited to half its duration.
static_assert(!highlightLeadReady(0, 16000, 7999));
static_assert(highlightLeadReady(0, 16000, 8000));
// A short unit must play at least half before the visual advances.
static_assert(!highlightLeadReady(1000, 3000, 1999));
static_assert(highlightLeadReady(1000, 3000, 2000));
static_assert(!highlightLeadReady(1000, 1000, 1000));
static_assert(!highlightLeadReady(3000, 1000, 1000));
// The sample counter can wrap on long sessions.
static_assert(highlightLeadReady(0xfffffff0u, 0x1010u, 0x810u));
static_assert(!highlightLeadReady(0xfffffff0u, 0x1010u, 0x7ffu));

int main() { std::cout << "PASS: speed strategy and sample lead boundaries\n"; }
