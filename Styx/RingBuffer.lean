import Styx.Spec

namespace Styx.RingBuffer

inductive RingBufferError where
  | full
  | empty
  deriving Repr, BEq, DecidableEq

instance : WireCodec RingBufferError where
  encode
    | .full  => ByteArray.mk #[1]
    | .empty => ByteArray.mk #[2]
  decode buf pos := do
    let (tag, next) ← WireCodec.decode (α := UInt8) buf pos
    match tag with
    | 1 => .ok (.full, next)
    | 2 => .ok (.empty, next)
    | _ => .error s!"invalid RingBufferError tag: {tag}"

inductive InitError where
  | zeroCapacity
  deriving Repr, BEq, DecidableEq

instance : WireCodec InitError where
  encode
    | .zeroCapacity => ByteArray.mk #[1]
  decode buf pos := do
    let (tag, next) ← WireCodec.decode (α := UInt8) buf pos
    match tag with
    | 1 => .ok (.zeroCapacity, next)
    | _ => .error s!"invalid InitError tag: {tag}"

structure Config where
  capacity : UInt64
  deriving Repr, BEq

instance : WireCodec Config where
  encode c := WireCodec.encode c.capacity
  decode buf pos := do
    let (cap, next) ← WireCodec.decode (α := UInt64) buf pos
    .ok ({ capacity := cap }, next)

inductive Op where
  | push (value : Int64)
  | pop
  | clear
  deriving Repr, BEq

instance : WireCodec Op where
  encode
    | .push v => ByteArray.mk #[0] ++ WireCodec.encode v
    | .pop    => ByteArray.mk #[1]
    | .clear  => ByteArray.mk #[2]
  decode buf pos := do
    let (tag, p1) ← WireCodec.decode (α := UInt8) buf pos
    match tag with
    | 0 =>
      let (v, p2) ← WireCodec.decode (α := Int64) buf p1
      .ok (.push v, p2)
    | 1 => .ok (.pop, p1)
    | 2 => .ok (.clear, p1)
    | _ => .error s!"invalid Op tag: {tag}"

structure Observable where
  size     : UInt64
  capacity : UInt64
  deriving Repr, BEq

instance : WireCodec Observable where
  encode o := WireCodec.encode o.size ++ WireCodec.encode o.capacity
  decode buf pos := do
    let (sz, p1) ← WireCodec.decode (α := UInt64) buf pos
    let (cap, p2) ← WireCodec.decode (α := UInt64) buf p1
    .ok ({ size := sz, capacity := cap }, p2)

structure State where
  capacity : Nat
  items    : List Int64
  deriving Repr, BEq

def init (c : Config) : Except InitError State :=
  if c.capacity == 0 then
    .error .zeroCapacity
  else
    .ok { capacity := c.capacity.toNat, items := [] }

def step (s : State) (op : Op) : State × Except RingBufferError Int64 :=
  match op with
  | .push v =>
    if s.items.length < s.capacity then
      ({ s with items := s.items ++ [v] }, .ok 0)
    else
      (s, .error .full)
  | .pop =>
    match s.items with
    | []      => (s, .error .empty)
    | x :: xs => ({ s with items := xs }, .ok x)
  | .clear =>
    ({ s with items := [] }, .ok 0)

def observe (s : State) : Observable :=
  { size := s.items.length.toUInt64, capacity := s.capacity.toUInt64 }

def Invariant (s : State) : Prop :=
  0 < s.capacity ∧ s.items.length ≤ s.capacity

theorem inv_init (c : Config) (s : State) (h : init c = .ok s) : Invariant s := by
  unfold init at h
  split at h
  · cases h
  · rename_i hne
    injection h with hs
    subst hs
    refine ⟨?_, by simp⟩
    have hnz : c.capacity.toNat ≠ 0 := by
      intro hz
      apply hne
      simp [UInt64.toNat_eq_iff_eq] at hz
      exact beq_iff_eq.mpr hz
    omega

theorem inv_step (s : State) (op : Op) (h : Invariant s) : Invariant (step s op).1 := by
  obtain ⟨hpos, hlen⟩ := h
  cases op with
  | push v =>
    unfold step
    split
    · rename_i hlt
      exact ⟨hpos, by simp; omega⟩
    · exact ⟨hpos, hlen⟩
  | pop =>
    unfold step
    cases hitems : s.items with
    | nil => exact ⟨hpos, hlen⟩
    | cons x xs =>
      rw [hitems] at hlen
      simp at hlen
      exact ⟨hpos, by omega⟩
  | clear =>
    exact ⟨hpos, by simp⟩

theorem init_ok : ∃ c s, init c = .ok s :=
  ⟨{ capacity := 1 }, { capacity := 1, items := [] }, by decide⟩

def spec : StateMachineSpec Config State Op (Except RingBufferError Int64) Observable InitError where
  init      := init
  step      := step
  observe   := observe
  Invariant := Invariant
  inv_init  := inv_init
  inv_step  := inv_step
  init_ok   := init_ok

end Styx.RingBuffer
