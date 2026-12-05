// This executable alone interposes the replaceable C++ allocation functions.
// Count only during a single draw, not fixture construction or Catch reporting.
// Labels in that case use inline Screen graphemes (no spill-table allocations).
#include <cstddef>
#include <cstdlib>
#include <new>

#include "termforge/widgets/tree_view.hpp"

namespace {
thread_local bool counting = false;
thread_local std::size_t allocations = 0;

auto allocate(std::size_t size) -> void* {
  if (counting) ++allocations;
  if (auto* p = std::malloc(size == 0 ? 1 : size)) return p;
  throw std::bad_alloc{};
}

auto allocate_aligned(std::size_t size, std::align_val_t alignment) -> void* {
  if (counting) ++allocations;
  void* p = nullptr;
  if (posix_memalign(&p, static_cast<std::size_t>(alignment),
                     size == 0 ? 1 : size) == 0)
    return p;
  throw std::bad_alloc{};
}
} // namespace

auto operator new(std::size_t size) -> void* { return allocate(size); }
auto operator new[](std::size_t size) -> void* { return allocate(size); }
auto operator new(std::size_t size, std::align_val_t alignment) -> void* {
  return allocate_aligned(size, alignment);
}
auto operator new[](std::size_t size, std::align_val_t alignment) -> void* {
  return allocate_aligned(size, alignment);
}
// Cover nothrow forms too, so sanitizer builds never pair a runtime-provided
// nothrow allocation with this executable's free-backed delete.
auto operator new(std::size_t size, const std::nothrow_t&) noexcept -> void* {
  try { return ::operator new(size); } catch (...) { return nullptr; }
}
auto operator new[](std::size_t size, const std::nothrow_t&) noexcept -> void* {
  try { return ::operator new[](size); } catch (...) { return nullptr; }
}
auto operator new(std::size_t size, std::align_val_t alignment,
                  const std::nothrow_t&) noexcept -> void* {
  try { return ::operator new(size, alignment); } catch (...) { return nullptr; }
}
auto operator new[](std::size_t size, std::align_val_t alignment,
                    const std::nothrow_t&) noexcept -> void* {
  try { return ::operator new[](size, alignment); } catch (...) { return nullptr; }
}
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept {
  std::free(p);
}
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept {
  std::free(p);
}
void operator delete[](void* p, std::align_val_t,
                       const std::nothrow_t&) noexcept {
  std::free(p);
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, std::align_val_t) noexcept { std::free(p); }
void operator delete[](void* p, std::align_val_t) noexcept { std::free(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept {
  std::free(p);
}
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept {
  std::free(p);
}

namespace tree_test {
auto draw_allocations(termforge::TreeView& tree, termforge::Screen& screen)
    -> std::size_t {
  struct Scope {
    Scope() { allocations = 0; counting = true; }
    ~Scope() { counting = false; }
  } scope;
  tree.draw(screen);
  return allocations;
}
} // namespace tree_test
