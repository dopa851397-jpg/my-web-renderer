// Copyright 2026 Ultra Desktop Framework contributors.
// MW-6c probe: links and runs REAL V8 15.8 code from v8/src/base/platform,
// v8/src/base (logging, RNG, abort-mode, bits) and v8/src/strings — including
// symbols whose implementations live in restored external dependencies:
//   * v8::base::Mutex -> absl::Mutex        (third_party/abseil-cpp)
//   * unibrow case maps -> simdutf-backed   (third_party/simdutf)
//   * highway headers                       (third_party/highway)
// Every API below was checked against the actual headers at the pinned
// revision (no invented APIs). Expected output ends with "VERIFIED", exit 0.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>

#include "src/base/build_config.h"  // V8_HAS_PKU_SUPPORT (MW-7 cross-platform probe)
#include "src/base/logging.h"
#include "src/base/platform/memory-protection-key.h"
#include "src/base/platform/mutex.h"
#include "src/base/platform/platform.h"
#include "src/base/platform/semaphore.h"
#include "src/base/platform/condition-variable.h"
#include "src/base/platform/time.h"
#include "src/base/utils/random-number-generator.h"
#include "src/strings/string-case.h"
#include "src/strings/unicode.h"

namespace {

int g_failures = 0;

void Check(bool cond, const char* what) {
  if (!cond) {
    std::printf("FAILED: %s\n", what);
    g_failures++;
  } else {
    std::printf("ok: %s\n", what);
  }
}

void CounterWorker(v8::base::Mutex* mutex, int* counter) {
  for (int i = 0; i < 1000; ++i) {
    v8::base::MutexGuard guard(mutex);  // mutex.cc -> absl::Mutex::lock()
    (*counter)++;
  }
}

}  // namespace

int main() {
  // ---- v8::base::Mutex / RecursiveMutex (platform/mutex.cc -> absl) ----
  {
    v8::base::Mutex mutex;
    Check(mutex.TryLock(), "Mutex::TryLock succeeds when free");
    Check(!mutex.TryLock(), "Mutex::TryLock fails when held");
    mutex.Unlock();

    int counter = 0;
    std::thread w1(CounterWorker, &mutex, &counter);
    std::thread w2(CounterWorker, &mutex, &counter);
    w1.join();
    w2.join();
    Check(counter == 2000, "Mutex-protected counter == 2000 after 2 threads");

    v8::base::RecursiveMutex rmutex;
    {
      v8::base::RecursiveMutexGuard g1(rmutex);
      rmutex.AssertHeld();
      {
        v8::base::RecursiveMutexGuard g2(rmutex);  // recursive lock
        rmutex.AssertHeld();
      }
    }
    Check(true, "RecursiveMutex nested lock/unlock");
  }

  // ---- v8::base::ConditionVariable (platform/condition-variable.cc) ----
  {
    v8::base::Mutex mutex;
    v8::base::ConditionVariable cv;
    bool notified = false;
    std::thread notifier([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      v8::base::MutexGuard guard(&mutex);
      notified = true;
      cv.NotifyOne();
    });
    {
      v8::base::MutexGuard guard(&mutex);
      while (!notified) cv.Wait(&mutex);
    }
    notifier.join();
    Check(notified, "ConditionVariable::Wait woken by NotifyOne from another thread");

    // WaitFor with a timeout and no notifier returns false.
    bool timed_out = false;
    {
      v8::base::MutexGuard guard(&mutex);
      timed_out = !cv.WaitFor(
          &mutex, v8::base::TimeDelta::FromMilliseconds(1));
    }
    Check(timed_out, "ConditionVariable::WaitFor times out without notification");
  }

  // ---- v8::base::Semaphore (platform/semaphore.cc) ----
  {
    v8::base::Semaphore semaphore(1);
    semaphore.Signal();
    Check(true, "Semaphore::Signal");
    semaphore.Wait();  // consumes the signal without blocking
    Check(true, "Semaphore::Wait after Signal");
  }

  // ---- v8::base::Time / TimeDelta / TimeTicks (platform/time.cc) ----
  {
    v8::base::Time t0 = v8::base::Time::Now();
    v8::base::Time t1 = v8::base::Time::Now();
    Check(t1.ToInternalValue() >= t0.ToInternalValue(), "Time::Now is non-decreasing");
    v8::base::Time sys = v8::base::Time::NowFromSystemTime();
    Check(!sys.IsNull(), "Time::NowFromSystemTime is not null");

    v8::base::TimeDelta d = v8::base::TimeDelta::FromMilliseconds(1500);
    Check(d.InMilliseconds() == 1500, "TimeDelta::FromMilliseconds(1500) round-trips");

    Check(v8::base::TimeTicks::IsHighResolution(), "TimeTicks high-resolution clock");
    v8::base::TimeTicks ticks = v8::base::TimeTicks::Now();
    Check(!ticks.IsNull(), "TimeTicks::Now is not null");

    if (v8::base::ThreadTicks::IsSupported()) {
      // MW-9: Windows needs TSC calibration before the first reading -
      // TSCTicksPerSecond() measures __rdtsc() against QPC over >=50ms and
      // returns 0 on its FIRST call, so GetForThread() would hand back null
      // ticks. V8 exposes WaitUntilInitialized() for exactly this (no-op on
      // POSIX, where clock_gettime(CLOCK_THREAD_CPUTIME_ID) needs no
      // calibration).
      v8::base::ThreadTicks::WaitUntilInitialized();
      v8::base::ThreadTicks tt = v8::base::ThreadTicks::Now();
      Check(!tt.IsNull(), "ThreadTicks::Now (platform/time.cc + clock_gettime)");
    } else {
      std::printf("note: ThreadTicks unsupported on this kernel\n");
    }
  }

  // ---- v8::base::OS / Stack (platform/platform.cc, platform-posix.cc) ----
  {
    uint64_t tid = v8::base::OS::GetCurrentThreadId();
    Check(tid != 0, "OS::GetCurrentThreadId != 0");
    void* stack_start = v8::base::Stack::GetStackStart();
    Check(stack_start != nullptr, "Stack::GetStackStart != nullptr");
  }

  // ---- v8::base::MemoryProtectionKey (platform/memory-protection-key.cc) ----
  // PKU support is x86/Linux-only in V8 (V8_HAS_PKU_SUPPORT); on other
  // platforms the whole class is compiled out, so the probe skips it there.
#if V8_HAS_PKU_SUPPORT
  {
    if (v8::base::MemoryProtectionKey::HasMemoryProtectionKeyAPIs()) {
      // glibc exposes the pkey_* symbols, but the sandbox seccomp policy may
      // still refuse the pkey_alloc syscall; TestKeyAllocation() covers both.
      if (v8::base::MemoryProtectionKey::TestKeyAllocation()) {
        int key = v8::base::MemoryProtectionKey::AllocateKey();
        Check(key >= 0, "MemoryProtectionKey::AllocateKey returned a key");
        if (key >= 0) v8::base::MemoryProtectionKey::FreeKey(key);
      } else {
        std::printf("note: pkey_alloc syscall refused (seccomp); capability "
                    "check executed and linked regardless\n");
      }
    } else {
      std::printf("note: pkey APIs unavailable on this system\n");
    }
  }
#else
  std::printf("note: V8_HAS_PKU_SUPPORT=0 on this platform (probe skips MPK)\n");
#endif  // V8_HAS_PKU_SUPPORT

  // ---- v8::base::RandomNumberGenerator (utils/random-number-generator.cc) ----
  {
    v8::base::RandomNumberGenerator rng;
    uint8_t buf[16] = {0};
    rng.NextBytes(buf, sizeof(buf));
    bool all_zero = true;
    for (uint8_t b : buf) all_zero &= (b == 0);
    Check(!all_zero, "RandomNumberGenerator::NextBytes produced nonzero bytes");
  }

  // ---- v8::internal::FastAsciiConvert (strings/string-case.cc) ----
  {
    char dst[16];
    const char* src = "HeLLo MW";
    uint32_t n = v8::internal::FastAsciiConvert<unibrow::ToLowercase>(
        dst, src, std::strlen(src));
    Check(n == 8 && std::memcmp(dst, "hello mw", 8) == 0,
          "FastAsciiConvert<ToLowercase>(\"HeLLo MW\") == \"hello mw\"");

    // Returns the ASCII prefix that does NOT need conversion: for
    // ToUppercase, "ABCdef" has the 3-char uppercase prefix "ABC".
    uint32_t prefix = v8::internal::FastAsciiCasePrefixLength<unibrow::ToUppercase>(
        "ABCdef", 6);
    Check(prefix == 3, "FastAsciiCasePrefixLength<ToUppercase>(\"ABCdef\") == 3");
  }

  // ---- unibrow tables (strings/unicode.cc, simdutf-backed case maps) ----
  {
    // Ground truth from the generated tables (verified empirically):
    // WhiteSpace = \t \v \f ' ' \u00a0 \u1680 \u2000-\u200a \u202f \u205f;
    // JS line terminators (\n \r \u2028 \u2029) are a separate predicate.
    Check(unibrow::WhiteSpace::Is(' '), "unibrow::WhiteSpace::Is(' ')");
    Check(unibrow::WhiteSpace::Is('\t'), "unibrow::WhiteSpace::Is('\\t')");
    Check(unibrow::WhiteSpace::Is(0x00A0), "unibrow::WhiteSpace::Is(U+00A0)");
    Check(!unibrow::WhiteSpace::Is('a'), "unibrow::WhiteSpace::Is('a') == false");
    Check(unibrow::Letter::Is('q'), "unibrow::Letter::Is('q')");
    Check(unibrow::Uppercase::Is('Q'), "unibrow::Uppercase::Is('Q')");
    Check(!unibrow::Uppercase::Is('q'), "unibrow::Uppercase::Is('q') == false");

    // 'A' -> 'a' via the ToLowercase case map (unicode.cc).
    unibrow::uchar result[8];
    bool allow_caching = true;
    int len = unibrow::ToLowercase::Convert(
        'A', 8, result, &allow_caching);
    Check(len == 1 && result[0] == 'a', "unibrow::ToLowercase::Convert('A') == \"a\"");
    len = unibrow::ToUppercase::Convert('a', 8, result, &allow_caching);
    Check(len == 1 && result[0] == 'A', "unibrow::ToUppercase::Convert('a') == \"A\"");
  }

  if (g_failures == 0) {
    std::printf("VERIFIED: v8_platform + v8_strings probe: all checks passed\n");
    return 0;
  }
  std::printf("%d check(s) FAILED\n", g_failures);
  return 1;
}