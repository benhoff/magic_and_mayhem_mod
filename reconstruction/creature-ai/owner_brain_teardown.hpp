#pragma once
#include "owner_observation_snapshots.hpp"
#include "owner_task_sources.hpp"
#include "owner_task_storage.hpp"
#include <functional>
#include <stdexcept>

namespace mnm::reconstruction::combat {
// Callbacks for exact Chaos.exe 0x004156b0 OwnerBrain::Reset evaluator
// re-registration (G06 Kind-0 fallback allocation + G07 0x5d8474 factory clone).
struct OwnerBrainResetHooks {
  // G06 (0x0041598d): allocate + construct Kind-0 fallback (0x14b B, vtable 0x5c53c0),
  // returning 0 on allocation failure (which pushes NULL onto +0x04 per 0x4159a0).
  std::function<std::uint32_t()> allocKind0Fallback;
  // G07 (0x004159cb): call factory vtable+4 Clone() for each non-null entry in 0x5d8474.
  std::function<std::uint32_t(std::uint32_t factoryPtr)> cloneFactory;
  // Append pointer onto primary task vector at brain+0x04 (0x42ad90); if omitted,
  // appends in-place when begin+end < cap.
  std::function<void(std::uint32_t vecHeader, std::uint32_t value)> pushTask;
  // Address of null-terminated factory table (default 0x5d8474).
  std::uint32_t factoryTableAddr = 0x5d8474u;
};

// NoCD40209ca7 normal 415ac0/4c0920 lifecycle and 4156b0 whole-brain reset over
// checked value-address storage. M also provides actorPool(), global words, and
// optional set8(addr, byte) (or 32-bit RMW fallback via get32/set32).
template <class M> class OwnerBrainTeardown {
  using U = std::uint32_t;
  M &m;
  OwnerTaskSources<M> sources;
  OwnerTaskStorage<M> tasks;
  OwnerObservationSnapshots<M> snapshots;
  U r(U p) { return m.get32(p); }
  void w(U p, U v) { m.set32(p, v); }
  void w8(U p, std::uint8_t v) {
    const U aligned = p & ~3u;
    const U shift = (p & 3u) * 8u;
    const U cur = r(aligned);
    w(aligned, (cur & ~(0xffu << shift)) | (U(v) << shift));
  }
  void clearTreeKeepHead(U h, U global, bool observation = false) {
    U head = r(h + 4), nil = r(global);
    if (!head || !nil)
      throw std::invalid_argument("brain tree ownership");
    if (r(h + 12) != 0u) {
      nodes(r(head + 4), nil, observation);
      w(head + 4, nil);
      w(h + 12, 0);
      w(head, head);
      w(head + 8, head);
    }
  }
  void pushVector32(U vecHeader, U val, const OwnerBrainResetHooks &hooks) {
    if (hooks.pushTask) {
      hooks.pushTask(vecHeader, val);
      return;
    }
    const U end = r(vecHeader + 8);
    const U cap = r(vecHeader + 12);
    if (!end || end + 4u > cap)
      throw std::out_of_range("brain task vector capacity exceeded during reset");
    w(end, val);
    w(vecHeader + 8, end + 4u);
  }
  void source(U p) {
    if (p) {
      sources.destroy(p);
      m.free(p);
    }
  }
  void task(U p) {
    if (p) {
      tasks.destroy(p);
      m.free(p);
    }
  }
  void vector(U h) {
    m.free(r(h + 4));
    for (U off : {4u, 8u, 12u})
      w(h + off, 0);
  }
  // Original whole-range erase: recurse right, destroy node, walk left.
  void nodes(U p, U nil, bool observation, unsigned depth = 0) {
    if (p == nil)
      return;
    if (!p || depth == 128)
      throw std::invalid_argument("brain tree domain");
    nodes(r(p + 8), nil, observation, depth + 1);
    U left = r(p);
    if (observation)
      snapshots.destroy(p + 24);
    m.free(p);
    nodes(left, nil, observation, depth + 1);
  }
  void tree(U h, U global, U counter, bool observation = false) {
    U head = r(h + 4), nil = r(global);
    if (!head || !nil || !r(counter))
      throw std::invalid_argument("brain tree ownership");
    nodes(r(head + 4), nil, observation);
    w(head + 4, nil);
    w(h + 12, 0);
    w(head, head);
    w(head + 8, head);
    m.free(head);
    w(h + 4, 0);
    w(h + 12, 0);
    w(counter, r(counter) - 1);
    if (!r(counter)) {
      m.free(nil);
      w(global, 0);
    }
  }
  void deque(U h) {
    while (r(h + 0x2c)) {
      w(h + 12, r(h + 12) + 4);
      w(h + 0x2c, r(h + 0x2c) - 1);
      if (!r(h + 0x2c) || r(h + 12) == r(h + 8)) {
        U slot = r(h + 16);
        w(h + 16, slot + 4);
        m.free(r(slot));
        if (!r(h + 0x2c)) {
          for (U off = 4; off <= 32; off += 4)
            w(h + off, 0);
          // 42f950 retains the freed map's pointer at+24/+28.
          m.free(r(h + 0x24));
        } else {
          U begin = r(r(h + 16));
          w(h + 4, begin);
          w(h + 8, begin + 0x1000);
          w(h + 12, begin);
        }
      }
    }
  }

public:
  explicit OwnerBrainTeardown(M &memory)
      : m(memory), sources(memory), tasks(memory), snapshots(memory) {}
  // 415ac0 leaves all owning collection headers and slots intact. Only the
  // secondary11e05 vector is deduplicated against the primary1a vector;
  // duplicate ownership elsewhere is outside the original valid domain.
  void releasePayloads(U brain) {
    for (U p = r(brain + 8); p != r(brain + 12); p += 4)
      task(r(p));
    for (U p = r(brain + 0x1e); p != r(brain + 0x22); p += 4)
      source(r(p));
    for (U p = r(brain + 0x11e09); p != r(brain + 0x11e0d); p += 4) {
      bool shared = false;
      for (U q = r(brain + 0x1e); q != r(brain + 0x22); q += 4)
        shared |= r(q) == r(p);
      if (!shared)
        source(r(p));
    }
    U pool = m.actorPool();
    for (U i = 0; i < 125; ++i)
      w(pool + i * 0xe4b + 0x678 + 4 * r(brain), 0);
    U head = r(brain + 0xbe), p = r(head);
    while (p != head) {
      task(r(p + 16));
      // 42dd00 increments the ordered tree cursor without erasing the node.
      U right = r(p + 8), nil = r(0x5faf50);
      if (right != nil) {
        p = right;
        while (r(p) != nil)
          p = r(p);
      } else {
        U parent = r(p + 4);
        while (p == r(parent + 8)) {
          p = parent;
          parent = r(parent + 4);
        }
        if (r(p + 8) != parent)
          p = parent;
      }
    }
    for (U owner = 0; owner < 8; ++owner)
      for (U bank = 0; bank < 2; ++bank) {
        U h = brain + 0x11c12 + owner * 48 + bank * 16;
        for (U q = r(h + 4); q != r(h + 8); q += 4)
          source(r(q));
      }
  }
  // Whole4c0920 normal path. The scalar maps have no value destructor;
  // task references in11dc3 are borrowed aliases of the owning collections.
  // The owner admission below is native policy, before any release.
  void destroy(U brain) {
    if (r(brain) > 1)
      throw std::invalid_argument("brain owner domain");
    releasePayloads(brain);
    tree(brain + 0x12088, 0x5faf20, 0x5faf24);
    sources.destroy(brain + 0x11f33);
    sources.destroy(brain + 0x11ea6);
    tree(brain + 0x11e15, 0x5faf58, 0x6e2048);
    vector(brain + 0x11e05);
    tree(brain + 0x11df5, 0x5faf54, 0x6e2044);
    vector(brain + 0x11de5);
    tree(brain + 0x11dc3, 0x5faf50, 0x6e2040);
    vector(brain + 0x11db3);
    // MSVC array destruction runs owner7 down to owner0, bank1 then bank0.
    for (U owner = 8; owner--;) {
      U h = brain + 0x11c02 + owner * 48;
      vector(h + 32);
      vector(h + 16);
      tree(h, 0x5faf4c, 0x6e204c, true);
    }
    tree(brain + 0xba, 0x5faf50, 0x6e2040);
    for (U off : {0x8au, 0x5au, 0x2au})
      deque(brain + off);
    vector(brain + 0x1a);
    vector(brain + 4);
  }
  // Exact Chaos.exe 0x004156b0 OwnerBrain::Reset (GAP-1K-15, #70 G01..G08):
  // Clears all owning containers without freeing the enclosing brain or RB-tree
  // sentinel heads, re-registers Kind-0 fallback (0x5c53c0) and 0x5d8474 cloned
  // task evaluators, clears all 8 owner observation trees + 8x2 knowledge cache
  // banks, and resets scalar/dirty flags (0x415a56..0x415aa6).
  void reset(U brain, const OwnerBrainResetHooks &hooks = {}) {
    if (r(brain) > 1u)
      throw std::invalid_argument("brain owner domain");

    // G01 (0x004156da): primary task vector (+0x04) non-empty clear.
    {
      const U begin = r(brain + 8), end = r(brain + 12);
      if (begin != end) {
        for (U p = begin; p != end; p += 4u)
          task(r(p));
        w(brain + 12, begin);
      }
    }

    // G02 (0x00415707): primary source vector (+0x1a) non-empty clear.
    {
      const U begin = r(brain + 0x1e), end = r(brain + 0x22);
      if (begin != end) {
        for (U p = begin; p != end; p += 4u)
          source(r(p));
        w(brain + 0x22, begin);
      }
    }

    // G03 (0x0041573b): 3 pending-queue deques (+0x2a, +0x5a, +0x8a) non-empty drain.
    for (U off : {0x2au, 0x5au, 0x8au}) {
      if (r(brain + off + 0x2cu) != 0u)
        deque(brain + off);
    }

    // G04 (0x00415908): secondary source vector (+0x11e05) non-empty clear.
    {
      const U begin = r(brain + 0x11e09), end = r(brain + 0x11e0d);
      if (begin != end)
        w(brain + 0x11e0d, begin);
    }

    // G05 (0x00415927): active-task RB-tree (+0xba) clear-without-destroying-head.
    if (r(brain + 0xc6) != 0u)
      clearTreeKeepHead(brain + 0xba, 0x5faf50u, false);

    // G06 (0x0041598d): Kind-0 fallback evaluator (0x14b B, vtable 0x5c53c0) push.
    {
      U kind0 = hooks.allocKind0Fallback ? hooks.allocKind0Fallback() : 0u;
      if (kind0 != 0u)
        w(kind0, 0x5c53c0u);
      pushVector32(brain + 4u, kind0, hooks);
    }

    // G07 (0x004159cb): global task-factory table (0x5d8474) null-terminated clone loop.
    if (hooks.factoryTableAddr != 0u && hooks.cloneFactory) {
      U entryAddr = hooks.factoryTableAddr;
      while (U factoryPtr = r(entryAddr)) {
        const U cloned = hooks.cloneFactory(factoryPtr);
        pushVector32(brain + 4u, cloned, hooks);
        entryAddr += 4u;
      }
    }

    // G08 (0x00415a20): clear 8 owner observation trees, 8x2 knowledge cache banks,
    // and per-owner dirty flags (+0x11d82 + owner*4).
    for (U owner = 0u; owner < 8u; ++owner) {
      const U treeBase = brain + 0x11c02u + owner * 48u;
      clearTreeKeepHead(treeBase, 0x5faf4cu, true);
      for (U bank = 0u; bank < 2u; ++bank) {
        const U bankHdr = brain + 0x11c12u + owner * 48u + bank * 16u;
        const U begin = r(bankHdr + 4u), end = r(bankHdr + 8u);
        if (begin != end)
          w(bankHdr + 8u, begin);
      }
      w(brain + 0x11d82u + owner * 4u, 0u);
    }

    // Exact 0x00415a56..0x00415aa6 scalar resets & dirty-flag initialization.
    w(brain + 0x11da2u, 0u);
    w(brain + 0x11da6u, 0u);
    w(brain + 0x14u, 0u);
    w8(brain + 0x18u, 0u);
    w(brain + 0x11dabu, 0u);
    w(brain + 0x11dafu, 0u);
    w(brain + 0x11fc8u, 0u);
    w(brain + 0x11fd4u, 0u);
    w8(brain + 0x11daau, 1u);
    w8(brain + 0x11dd3u, 1u);
    w8(brain + 0x11fe0u, 1u);
    w8(brain + 0x11fedu, 1u);
    w8(brain + 0x12073u, 1u);
    w8(brain + 0x12098u, 1u);
  }
};
} // namespace mnm::reconstruction::combat
