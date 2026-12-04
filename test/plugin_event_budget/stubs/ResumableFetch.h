#pragma once
#include <SecureHttpClient.h>
#include <cstddef>
namespace freeink {
struct FetchSink { std::function<bool(const uint8_t*,size_t)> write; std::function<bool()> rewind; std::function<void(size_t,size_t)> progress; };
struct FetchOptions { size_t startOffset=0; };
struct FetchResult { bool complete=false, stopped=false, aborted=false; size_t bytes=0,total=0; int status=-1; };
// These event tests never opt into the anonymous image-resume transport.
inline FetchResult fetchResumable(const std::string&, const FetchOptions&, const std::function<void(SecureHttpClient&,bool)>&, const FetchSink&, const SecureHttpClient::AbortCallback&) { return {}; }
}
