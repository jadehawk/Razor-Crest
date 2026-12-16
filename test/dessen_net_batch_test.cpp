#include <cassert>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "../dessen/freeink/DessenNetBatch.h"

using namespace dessen::netbatch;

static void field(std::vector<uint8_t>& out, uint32_t value) {
  const auto offset = out.size();
  out.resize(offset + 4);
  write32(out.data() + offset, value);
}

static void entry(std::vector<uint8_t>& out, const std::string& head, uint32_t offset, uint32_t len, uint32_t cap) {
  field(out, head.size());
  field(out, offset);
  field(out, len);
  field(out, cap);
  out.insert(out.end(), head.begin(), head.end());
}

int main() {
  std::vector<uint8_t> raw;
  field(raw, 2);
  entry(raw, "PUT https://example.test/a", 0, 8, 64);
  entry(raw, "GET https://example.test/b", 8, 0, 80);
  Plan plan;
  assert(plan.parse(raw.data(), raw.size(), 8, 112));
  assert(plan.count == 2 && plan.entries[0].bodySize == 8 && plan.entries[1].bodyOffset == 8);
  uint8_t out[112]{};
  int calls = 0;
  const auto send = [&](const Entry&, uint8_t* response) {
    ++calls;
    response[0] = 0;
    response[1] = 200;
    response[2] = response[3] = 0;
    response[4] = 42;
    return 1;
  };
  assert(execute(plan, out, send, [] { return false; }) == 18);
  assert(calls == 2 && read32(out) == 1 && read32(out + 9) == 1 && out[17] == 42);
  calls = 0;
  assert(execute(
             plan, out,
             [&](const Entry&, uint8_t* response) {
               ++calls;
               response[0] = 1;
               response[1] = 145;
               return 0;
             },
             [] { return false; }) == 12);
  assert(calls == 1 && read32(out + 8) == static_cast<uint32_t>(DSN_BATCH_SKIPPED));
  calls = 0;
  assert(execute(
             plan, out,
             [&](const Entry&, uint8_t*) {
               ++calls;
               return DSN_ERR_IO;
             },
             [] { return false; }) == 8);
  assert(calls == 1 && read32(out) == static_cast<uint32_t>(DSN_ERR_IO) &&
         read32(out + 4) == static_cast<uint32_t>(DSN_BATCH_SKIPPED));
  // The firmware-specific TLS memory error must survive packing unchanged.
  constexpr int netErrMemory = -9;
  calls = 0;
  assert(execute(
             plan, out,
             [&](const Entry&, uint8_t*) {
               ++calls;
               return netErrMemory;
             },
             [] { return false; }) == 8);
  assert(calls == 1 && read32(out) == static_cast<uint32_t>(netErrMemory) &&
         read32(out + 4) == static_cast<uint32_t>(DSN_BATCH_SKIPPED));
  calls = 0;
  assert(execute(plan, out, send, [&] { return calls > 0; }) == 13);
  assert(calls == 1 && read32(out + 9) == static_cast<uint32_t>(DSN_BATCH_SKIPPED));
  calls = 0;
  assert(execute(
             plan, out,
             [&](const Entry&, uint8_t* response) {
               ++calls;
               response[0] = 0;
               response[1] = 200;
               std::memset(response + 4, 7, 40);
               return 40;
             },
             [] { return false; }) == 52);
  assert(calls == 1 && read32(out) == 40 && read32(out + 48) == static_cast<uint32_t>(DSN_BATCH_NO_SPACE));
  calls = 0;
  assert(execute(
             plan, out,
             [&](const Entry&, uint8_t*) {
               ++calls;
               return 999;
             },
             [] { return false; }) == 8);
  assert(calls == 1 && read32(out) == static_cast<uint32_t>(DSN_ERR_TOO_BIG));
  // The detached firmware path must not reserve any response memory before
  // the first transport, and must retain only the actual prior records.
  std::vector<uint8_t> packed;
  uint8_t response[80]{};
  const auto append = [&](const StagedResponse& r) {
    field(packed, static_cast<uint32_t>(r.code));
    if (r.size) packed.insert(packed.end(), r.data, r.data + r.size);
    return true;
  };
  calls = 0;
  assert(executeStaged(
             plan,
             [&](const Entry& e) {
               assert(packed.size() == (calls == 0 ? 0u : 9u));
               const int code = send(e, response);
               return StagedResponse{code, response, 5};
             },
             append, [] { return false; }) == 18);
  assert(calls == 2 && packed.size() == 18 && read32(packed.data()) == 1 && read32(packed.data() + 9) == 1 &&
         packed[17] == 42);
  packed.clear();
  calls = 0;
  assert(executeStaged(
             plan,
             [&](const Entry&) {
               ++calls;
               response[0] = 1;
               response[1] = 145;
               return StagedResponse{0, response, 4};
             },
             append, [] { return false; }) == 12);
  assert(calls == 1 && read32(packed.data() + 8) == static_cast<uint32_t>(DSN_BATCH_SKIPPED));
  packed.clear();
  calls = 0;
  assert(executeStaged(
             plan,
             [&](const Entry&) {
               ++calls;
               return StagedResponse{DSN_ERR_IO, nullptr, 0};
             },
             append, [] { return false; }) == 8);
  assert(calls == 1 && read32(packed.data()) == static_cast<uint32_t>(DSN_ERR_IO) &&
         read32(packed.data() + 4) == static_cast<uint32_t>(DSN_BATCH_SKIPPED));
  packed.clear();
  calls = 0;
  assert(executeStaged(
             plan, [&](const Entry& e) { return StagedResponse{send(e, response), response, 5}; }, append,
             [&] { return calls > 0; }) == 13);
  assert(calls == 1 && read32(packed.data() + 9) == static_cast<uint32_t>(DSN_BATCH_SKIPPED));
  packed.clear();
  calls = 0;
  assert(executeStaged(
             plan,
             [&](const Entry&) {
               ++calls;
               response[0] = 0;
               response[1] = 200;
               std::memset(response + 4, 7, 40);
               return StagedResponse{40, response, 44};
             },
             append, [] { return false; }) == 52);
  assert(calls == 1 && read32(packed.data()) == 40 &&
         read32(packed.data() + 48) == static_cast<uint32_t>(DSN_BATCH_NO_SPACE));
  packed.clear();
  calls = 0;
  assert(executeStaged(
             plan,
             [&](const Entry&) {
               ++calls;
               return StagedResponse{999, response, 4};
             },
             append, [] { return false; }) == 8);
  assert(calls == 1 && read32(packed.data()) == static_cast<uint32_t>(DSN_ERR_TOO_BIG));
  packed.clear();
  calls = 0;
  assert(executeStaged(
             plan, [&](const Entry& e) { return StagedResponse{send(e, response), response, 5}; },
             [](const StagedResponse&) { return false; }, [] { return false; }) == DSN_ERR_IO);
  assert(calls == 1);  // allocation failure never replays a request or sends later writes
  assert(!plan.parse(raw.data(), raw.size() - 1, 8, 112));
  assert(!plan.parse(raw.data(), raw.size(), 7, 112));
  assert(!plan.parse(raw.data(), raw.size(), 8, 80));
  assert(!plan.parse(raw.data(), raw.size(), 8, DSN_BATCH_MAX_RESPONSE + 1));
  auto bad = raw;
  write32(bad.data(), 5);
  assert(!plan.parse(bad.data(), bad.size(), 8, 112));
  bad = raw;
  bad[20] = 0;
  assert(!plan.parse(bad.data(), bad.size(), 8, 112));
  bad = raw;
  write32(bad.data() + 8, 0xffffffff);
  assert(!plan.parse(bad.data(), bad.size(), 8, 112));
  std::cout << "Batch framing, ordering, HTTP errors, cancellation, capacity and malformed input: PASS\n";
}
