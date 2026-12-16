#include <stdint.h>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

#include "CatalogRequestBudget.h"

int main() {
  using catalogrequest::Budget;
  using catalogrequest::Stop;
  Budget budget;
  // The same operation can attempt protocol fallback, but never receives a new deadline.
  budget.begin(100);
  assert(!budget.poll(10100, false, false, true));
  assert(!budget.poll(30099, false, false, true));
  assert(budget.poll(30100, false, false, true));
  assert(budget.stopReason() == Stop::Timeout);
  assert(!budget.userCancelled());
  assert(budget.poll(30101, false, false, true));

  // Only a new explicit action clears a stopped request.
  budget.begin(40000);
  assert(!budget.poll(40001, false, false, true));
  assert(budget.poll(40002, true, false, true));
  assert(budget.userCancelled() && budget.stopReason() == Stop::Back);
  assert(budget.poll(40003, false, false, true));

  budget.begin(50000);
  assert(budget.poll(50001, true, true, false));
  assert(budget.userCancelled() && budget.stopReason() == Stop::Home);

  budget.begin(60000);
  assert(budget.poll(60001, false, false, false));
  assert(!budget.userCancelled() && budget.stopReason() == Stop::Offline);
  assert(budget.poll(60002, false, false, true));

  // Unsigned elapsed arithmetic is safe when the device timer rolls over.
  budget.begin(UINT32_MAX - 100);
  assert(!budget.poll(100, false, false, true));
  assert(budget.poll(29900, false, false, true));
  assert(budget.stopReason() == Stop::Timeout);
}
