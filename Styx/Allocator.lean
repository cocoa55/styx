module

public import Styx.Spec
meta import Styx.Deriving
meta import Styx.Range

@[expose] public section

namespace Styx.Allocator

inductive AllocError where
  | invalidArgs
  | outOfMemory
  | invalidFree
  deriving Repr, BEq, DecidableEq, WireCodec

inductive InitError where
  | zeroPool
  | poolTooLarge
  deriving Repr, BEq, DecidableEq, WireCodec

structure Config where
  poolSize : UInt32
  deriving Repr, BEq, DecidableEq, WireCodec

attribute [cpp_range(0, 64)] Config.poolSize

inductive Op where
  | alloc (size : UInt32) (align : UInt32)
  | free (addr : UInt32)
  deriving Repr, BEq, DecidableEq, WireCodec

structure Observable where
  liveBlocks : UInt32
  liveBytes  : UInt32
  deriving Repr, BEq, DecidableEq, WireCodec

structure Block where
  addr : Nat
  size : Nat
  deriving Repr, BEq, DecidableEq, Hashable

structure State where
  poolSize : Nat
  live     : List Block
  deriving Repr

def isPow2 (a : UInt32) : Bool :=
  a != 0 && (a &&& (a - 1)) == 0

def disjoint (a b : Block) : Bool :=
  decide (a.addr + a.size ≤ b.addr ∨ b.addr + b.size ≤ a.addr)

def alignUp (pos align : Nat) : Nat :=
  if align == 0 then pos
  else ((pos + align - 1) / align) * align

def insertSorted (b : Block) : List Block → List Block
  | [] => [b]
  | x :: xs => if b.addr ≤ x.addr then b :: x :: xs else x :: insertSorted b xs

def sortBlocks : List Block → List Block
  | [] => []
  | b :: bs => insertSorted b (sortBlocks bs)

instance : BEq State where
  beq a b := a.poolSize == b.poolSize && sortBlocks a.live == sortBlocks b.live

instance : Hashable State where
  hash s := mixHash (hash s.poolSize) (hash (sortBlocks s.live))

def gapFits (gapStart gapEnd size align : Nat) : Bool :=
  let start := alignUp gapStart align
  decide (start + size ≤ gapEnd)

def hasFitSorted (poolSize size align : Nat) : Nat → List Block → Bool
  | cursor, [] => gapFits cursor poolSize size align
  | cursor, b :: bs =>
    gapFits cursor b.addr size align || hasFitSorted poolSize size align (b.addr + b.size) bs

def hasFit (poolSize : Nat) (live : List Block) (size align : Nat) : Bool :=
  hasFitSorted poolSize size align 0 (sortBlocks live)

def removeAddr (addr : Nat) : List Block → Option (Block × List Block)
  | [] => none
  | b :: bs =>
    if b.addr = addr then some (b, bs)
    else (removeAddr addr bs).map fun (x, r) => (x, b :: r)

def init (c : Config) : Except InitError State :=
  if c.poolSize = 0 then .error .zeroPool
  else if c.poolSize > 4096 then .error .poolTooLarge
  else .ok { poolSize := c.poolSize.toNat, live := [] }

def check (s : State) (op : Op) (resp : Except AllocError UInt32) : Option State :=
  match op with
  | .alloc size align =>
    if size = 0 ∨ !isPow2 align then
      match resp with
      | .error .invalidArgs => some s
      | _ => none
    else
      match resp with
      | .error .outOfMemory =>
        if !hasFit s.poolSize s.live size.toNat align.toNat then some s else none
      | .ok addr =>
        let cand : Block := { addr := addr.toNat, size := size.toNat }
        if cand.addr % align.toNat == 0 &&
           cand.addr + cand.size ≤ s.poolSize &&
           s.live.all (disjoint cand) then
          some { s with live := cand :: s.live }
        else
          none
      | _ => none
  | .free addr =>
    match removeAddr addr.toNat s.live with
    | none =>
      match resp with
      | .error .invalidFree => some s
      | _ => none
    | some (b, rest) =>
      match resp with
      | .ok freedSize =>
        if freedSize.toNat == b.size then some { s with live := rest } else none
      | _ => none

def observe (s : State) : Observable :=
  let total := s.live.foldl (fun acc b => acc + b.size) 0
  { liveBlocks := UInt32.ofNat s.live.length, liveBytes := UInt32.ofNat total }

def BlockValid (poolSize : Nat) (b : Block) : Prop :=
  0 < b.size ∧ b.addr + b.size ≤ poolSize

def PairwiseDisjoint : List Block → Prop
  | [] => True
  | b :: bs => (∀ x ∈ bs, disjoint b x = true) ∧ PairwiseDisjoint bs

def Invariant (s : State) : Prop :=
  0 < s.poolSize ∧ (∀ b ∈ s.live, BlockValid s.poolSize b) ∧ PairwiseDisjoint s.live

theorem removeAddr_mem (addr : Nat) (l : List Block) (b : Block) (r : List Block)
    (h : removeAddr addr l = some (b, r)) : ∀ x ∈ r, x ∈ l := by
  induction l generalizing b r with
  | nil => simp [removeAddr] at h
  | cons y ys ih =>
    simp only [removeAddr] at h
    split at h
    · cases h; intro x hx; exact List.mem_cons_of_mem _ hx
    · cases hr : removeAddr addr ys with
      | none => simp [hr] at h
      | some p =>
        obtain ⟨b', r'⟩ := p
        simp [hr] at h
        obtain ⟨rfl, rfl⟩ := h
        intro x hx
        simp only [List.mem_cons] at hx ⊢
        rcases hx with rfl | hx
        · exact Or.inl rfl
        · exact Or.inr (ih _ _ hr x hx)

theorem removeAddr_disjoint (addr : Nat) (l : List Block) (b : Block) (r : List Block)
    (h : removeAddr addr l = some (b, r)) (hd : PairwiseDisjoint l) : PairwiseDisjoint r := by
  induction l generalizing b r with
  | nil => simp [removeAddr] at h
  | cons y ys ih =>
    simp only [removeAddr] at h
    obtain ⟨hy, hys⟩ := hd
    split at h
    · cases h; exact hys
    · cases hr : removeAddr addr ys with
      | none => simp [hr] at h
      | some p =>
        obtain ⟨b', r'⟩ := p
        simp [hr] at h
        obtain ⟨rfl, rfl⟩ := h
        exact ⟨fun x hx => hy x (removeAddr_mem addr ys _ _ hr x hx), ih _ _ hr hys⟩

theorem inv_init (c : Config) (s : State) (h : init c = .ok s) : Invariant s := by
  unfold init at h
  split at h
  · cases h
  · split at h
    · cases h
    · rename_i hne _
      cases h
      refine ⟨?_, by simp, trivial⟩
      have : c.poolSize.toNat ≠ 0 := fun hz => hne (UInt32.toNat_inj.mp (by simpa using hz))
      simp; omega

theorem inv_check (s : State) (op : Op) (resp : Except AllocError UInt32) (s' : State)
    (h : Invariant s) (hc : check s op resp = some s') : Invariant s' := by
  obtain ⟨hpos, hvalid, hdisj⟩ := h
  cases op with
  | alloc size align =>
    unfold check at hc
    dsimp only at hc
    split at hc
    · cases resp with
      | ok _ => cases hc
      | error e =>
        cases e <;> simp at hc
        subst hc; exact ⟨hpos, hvalid, hdisj⟩
    · rename_i hok
      have hsz0 : size ≠ 0 := fun hz => hok (Or.inl hz)
      cases resp with
      | error e =>
        cases e <;> simp at hc
        obtain ⟨_, rfl⟩ := hc
        exact ⟨hpos, hvalid, hdisj⟩
      | ok addr =>
        simp only [Bool.and_eq_true, decide_eq_true_eq, List.all_eq_true] at hc
        split at hc
        · rename_i hcond
          cases hc
          obtain ⟨⟨_, hbound⟩, hall⟩ := hcond
          refine ⟨hpos, ?_, hall, hdisj⟩
          intro x hx
          simp only [List.mem_cons] at hx
          rcases hx with rfl | hx
          · refine ⟨?_, hbound⟩
            have : size.toNat ≠ 0 := fun hz => hsz0 (UInt32.toNat_inj.mp (by simpa using hz))
            simp; omega
          · exact hvalid x hx
        · cases hc
  | free addr =>
    unfold check at hc
    dsimp only at hc
    cases hr : removeAddr addr.toNat s.live with
    | none =>
      rw [hr] at hc
      cases resp with
      | ok _ => cases hc
      | error e =>
        cases e <;> simp at hc
        subst hc; exact ⟨hpos, hvalid, hdisj⟩
    | some p =>
      obtain ⟨b, rest⟩ := p
      rw [hr] at hc
      cases resp with
      | error _ => cases hc
      | ok fsz =>
        simp only at hc
        split at hc
        · cases hc
          exact ⟨hpos, fun x hx => hvalid x (removeAddr_mem addr.toNat s.live b rest hr x hx),
                 removeAddr_disjoint addr.toNat s.live b rest hr hdisj⟩
        · cases hc

theorem init_ok : ∃ c s, init c = .ok s :=
  ⟨{ poolSize := 16 }, { poolSize := 16, live := [] }, rfl⟩

def spec : RelationalSpec Config State Op (Except AllocError UInt32) Observable InitError where
  init      := init
  check     := check
  observe   := observe
  Invariant := Invariant
  inv_init  := inv_init
  inv_check := inv_check
  init_ok   := init_ok

end Styx.Allocator
