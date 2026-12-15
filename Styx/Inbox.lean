module

public import Styx.Spec
meta import Styx.Deriving

@[expose] public section

namespace Styx.Inbox

structure Config where
  capacity : UInt8
  deriving Repr, BEq, WireCodec

attribute [cpp_range(1, 8)] Config.capacity

inductive InitError where
  | zeroCapacity
  deriving Repr, BEq, WireCodec

inductive Op where
  | post (topic : String) (bodies : List ByteArray)
  | take
  | drop (topic : String)
  deriving Repr, WireCodec

inductive Reply where
  | posted (count : UInt8)
  | empty
  | message (topic : String) (body : ByteArray)
  | dropped (count : UInt8)
  deriving Repr, WireCodec

structure Observable where
  size : UInt8
  topics : List String
  bytes : UInt32
  deriving Repr, BEq, WireCodec

structure State where
  capacity : Nat
  msgs : List (String × ByteArray)

instance : BEq State where
  beq a b :=
    a.capacity == b.capacity &&
      a.msgs.length == b.msgs.length &&
      (a.msgs.zip b.msgs).all fun (x, y) => x.1 == y.1 && x.2.data == y.2.data

instance : Hashable State where
  hash s :=
    s.msgs.foldl
      (fun h (t, b) =>
        let h1 := mixHash h (hash t)
        b.data.foldl (fun acc byte => mixHash acc (hash byte)) h1)
      (hash s.capacity)

def init (c : Config) : Except InitError State :=
  if c.capacity = 0 then .error .zeroCapacity else .ok { capacity := c.capacity.toNat, msgs := [] }

def step (s : State) (op : Op) : State × Reply :=
  match op with
  | .post t bs =>
    let taken := bs.take (s.capacity - s.msgs.length)
    ({ s with msgs := s.msgs ++ taken.map (t, ·) }, .posted (UInt8.ofNat taken.length))
  | .take =>
    match s.msgs with
    | [] => (s, .empty)
    | (t, b) :: rest => ({ s with msgs := rest }, .message t b)
  | .drop t =>
    let kept := s.msgs.filter (·.1 != t)
    ({ s with msgs := kept }, .dropped (UInt8.ofNat (s.msgs.length - kept.length)))

def observe (s : State) : Observable :=
  { size := UInt8.ofNat s.msgs.length
    topics := s.msgs.map (·.1)
    bytes := UInt32.ofNat (s.msgs.foldl (fun n m => n + m.2.size) 0) }

def Invariant (s : State) : Prop :=
  s.msgs.length ≤ s.capacity

theorem inv_init (c : Config) (s : State) (h : init c = .ok s) : Invariant s := by
  unfold init at h
  split at h
  · cases h
  · cases h; simp [Invariant]

theorem inv_step (s : State) (op : Op) (h : Invariant s) : Invariant (step s op).1 := by
  unfold Invariant at *
  cases op with
  | post t bs => simp [step]; omega
  | take =>
    simp only [step]
    split <;> simp_all <;> omega
  | drop t => exact Nat.le_trans (List.length_filter_le _ _) h

theorem init_ok : ∃ c s, init c = .ok s :=
  ⟨{ capacity := 1 }, _, rfl⟩

def spec : StateMachineSpec Config State Op Reply Observable InitError where
  init      := init
  step      := step
  observe   := observe
  Invariant := Invariant
  inv_init  := inv_init
  inv_step  := inv_step
  init_ok   := init_ok

end Styx.Inbox
