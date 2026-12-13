import Styx.Spec

namespace Styx.RingBuffer

inductive RingBufferError where
  | full
  | empty
  deriving Repr, BEq, DecidableEq

instance : WireCodec RingBufferError where
  encode
    | .full  => ByteArray.mk #[0]
    | .empty => ByteArray.mk #[1]
  decode buf pos := do
    let (tag, next) ← WireCodec.decode (α := UInt8) buf pos
    match tag with
    | 0 => .ok (.full, next)
    | 1 => .ok (.empty, next)
    | _ => .error s!"invalid RingBufferError tag: {tag}"

inductive InitError where
  | zeroCapacity
  deriving Repr, BEq, DecidableEq

instance : WireCodec InitError where
  encode
    | .zeroCapacity => ByteArray.mk #[0]
  decode buf pos := do
    let (tag, next) ← WireCodec.decode (α := UInt8) buf pos
    match tag with
    | 0 => .ok (.zeroCapacity, next)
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
  if c.capacity = 0 then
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
  0 < s.capacity ∧ s.capacity < UInt64.size ∧ s.items.length ≤ s.capacity

theorem inv_init (c : Config) (s : State) (h : init c = .ok s) : Invariant s := by
  unfold init at h
  split at h
  · cases h
  · rename_i hne
    cases h
    have hlt := c.capacity.toNat_lt_size
    have hpos : c.capacity.toNat ≠ 0 := fun hz => hne (UInt64.toNat_inj.mp (by simpa using hz))
    simp only [Invariant, List.length_nil]
    omega

theorem inv_step (s : State) (op : Op) (h : Invariant s) : Invariant (step s op).1 := by
  obtain ⟨hpos, hbound, hlen⟩ := h
  cases op with
  | push v =>
    simp only [step]
    split
    · exact ⟨hpos, hbound, by simp; omega⟩
    · exact ⟨hpos, hbound, hlen⟩
  | pop =>
    simp only [step]
    split
    · exact ⟨hpos, hbound, hlen⟩
    · rename_i x xs heq
      rw [heq] at hlen
      exact ⟨hpos, hbound, by simp at hlen ⊢; omega⟩
  | clear =>
    exact ⟨hpos, hbound, by simp [step]⟩

theorem init_ok : ∃ c s, init c = .ok s :=
  ⟨{ capacity := 1 }, { capacity := 1, items := [] }, rfl⟩

theorem observe_faithful (s : State) (h : Invariant s) :
    (observe s).size.toNat = s.items.length ∧ (observe s).capacity.toNat = s.capacity := by
  obtain ⟨_, hbound, hlen⟩ := h
  have hsize : UInt64.size = 2 ^ 64 := rfl
  simp only [observe, Nat.toUInt64_eq]
  constructor <;> apply Nat.mod_eq_of_lt <;> omega

def spec : StateMachineSpec Config State Op (Except RingBufferError Int64) Observable InitError where
  init      := init
  step      := step
  observe   := observe
  Invariant := Invariant
  inv_init  := inv_init
  inv_step  := inv_step
  init_ok   := init_ok

end Styx.RingBuffer
