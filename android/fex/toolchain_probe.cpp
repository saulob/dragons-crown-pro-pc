// Compiled by tools/build-android.ps1 (-Check -Fex and -Fex) with the FEXCore flags before any dependency is built.
// Every failed capability reports one "DCP_PROBE" error line.
#include <version>

#include <atomic>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <memory_resource>
#include <ranges>
#include <span>
#include <vector>

#if !defined(__cpp_lib_atomic_ref) || __cpp_lib_atomic_ref < 201806L
#error "DCP_PROBE: libc++ has no std::atomic_ref (FEXCore SpinWaitLock, WritePriorityMutex, SHMStats, Arm64 fault emulation)"
#endif
#if !defined(__cpp_lib_ranges) || !defined(__cpp_lib_span) || !defined(__cpp_lib_bitops) || !defined(__cpp_lib_erase_if)
#error "DCP_PROBE: libc++ lacks <ranges>, <span>, <bit> or std::erase_if"
#endif
#if !defined(__cpp_concepts) || !defined(__cpp_consteval) || !defined(__cpp_impl_three_way_comparison)
#error "DCP_PROBE: the compiler lacks concepts, consteval or defaulted operator<=>"
#endif
#if !defined(__ARM_ARCH_ISA_A64) || !defined(__ARM_NEON)
#error "DCP_PROBE: the target is not AArch64 with NEON"
#endif
#if defined(__ARM_FEATURE_ATOMICS) || defined(__ARM_FEATURE_CRYPTO) || defined(__ARM_FEATURE_DOTPROD) || defined(__ARM_FEATURE_FP16_SCALAR_ARITHMETIC)
#error "DCP_PROBE: the CPU baseline is above Armv8.0-A (optional instructions must come from runtime detection)"
#endif
#if !__has_attribute(preserve_all)
#error "DCP_PROBE: the compiler lacks the preserve_all calling convention"
#endif

#ifdef __cpp_lib_atomic_ref
template<typename T>
T atomic_ref_operations(T* Value) {
  auto Ref = std::atomic_ref<T>(*Value);
  T Expected = Ref.load(std::memory_order_relaxed);
  Ref.compare_exchange_strong(Expected, Expected + 1, std::memory_order_acq_rel, std::memory_order_acquire);
  Ref.store(Expected, std::memory_order_release);
  return Ref.fetch_add(1) + Ref.fetch_sub(1) + Ref.exchange(0);
}

alignas(std::atomic_ref<uint32_t>::required_alignment) uint32_t Word32;
alignas(std::atomic_ref<uint64_t>::required_alignment) uint64_t Word64;
uint64_t use_atomic_ref() {
  return atomic_ref_operations(&Word32) + atomic_ref_operations(&Word64);
}
#endif

struct Ordered {
  int Value;
  auto operator<=>(const Ordered&) const = default;
};

template<typename T>
  requires(std::is_fundamental_v<T>)
T from_concept(T Value) {
  return Value;
}

int use_library(std::vector<int>& Values, std::span<const std::byte> Bytes) {
  constexpr auto Table = []() consteval { return 3; }();
  std::ranges::sort(Values);
  std::erase_if(Values, [](int V) { return V == Table; });
  std::pmr::memory_resource* Resource = std::pmr::get_default_resource();
  return std::countr_zero(8U) + from_concept(1) + static_cast<int>(Bytes.size()) + static_cast<int>(Resource != nullptr) +
         static_cast<int>(std::filesystem::path("a/b.c").stem().string().size()) + static_cast<int>(Ordered {1} < Ordered {2});
}

// What FEXCore's inline assembly and HostFeatures read, at the baseline.
uint64_t read_baseline_registers() {
  uint64_t Total {};
  uint64_t Value {};
#define DCP_READ(reg)                                \
  __asm volatile("mrs %[Res], " #reg : [Res] "=r"(Value)); \
  Total += Value
  DCP_READ(ID_AA64ISAR0_EL1);
  DCP_READ(ID_AA64ISAR1_EL1);
  DCP_READ(ID_AA64ISAR2_EL1);
  DCP_READ(ID_AA64PFR0_EL1);
  DCP_READ(ID_AA64PFR1_EL1);
  DCP_READ(ID_AA64MMFR0_EL1);
  DCP_READ(ID_AA64MMFR1_EL1);
  DCP_READ(ID_AA64MMFR2_EL1);
  DCP_READ(s3_0_c0_c4_4);
  DCP_READ(MIDR_EL1);
  DCP_READ(CTR_EL0);
  DCP_READ(DCZID_EL0);
  DCP_READ(FPCR);
  DCP_READ(CNTVCT_EL0);
#undef DCP_READ
  static uint64_t Futex;
  uint64_t* Address = &Futex;
  uint64_t Exclusive {};
  uint64_t Acquire {};
  __asm volatile("ldaxr %x[E], [%[A]]; wfe; ldar %x[Q], [%[A]]; isb; dc cvau, %[A]; dsb ish"
                 : [E] "=&r"(Exclusive), [Q] "=&r"(Acquire)
                 : [A] "r"(Address)
                 : "memory");
  return Total + Exclusive + Acquire;
}
