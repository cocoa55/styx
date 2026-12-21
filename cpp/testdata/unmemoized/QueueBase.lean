module

public import Styx.Spec
meta import Styx.Deriving

@[expose] public section

namespace QueueBase

open Styx

structure Config where
  capacity : UInt8
  deriving Repr, BEq, DecidableEq, WireCodec

inductive Op where
  | tryPush (value : Int64)
  | tryPop
  deriving Repr, BEq, DecidableEq, WireCodec

inductive Reply where
  | accepted (ok : Bool)
  | item (value : Option Int64)
  deriving Repr, BEq, DecidableEq, WireCodec

structure Observable where
  size : UInt64
  deriving Repr, BEq, DecidableEq, WireCodec

structure Core where
  capacity : Nat
  items    : List Int64

def initCore (c : Config) : Core :=
  { capacity := max c.capacity.toNat 1, items := [] }

def stepCore (q : Core) (op : Op) : Core × Reply :=
  match op with
  | .tryPush v =>
    if q.items.length < q.capacity then ({ q with items := q.items ++ [v] }, .accepted true)
    else (q, .accepted false)
  | .tryPop =>
    ({ q with items := q.items.tail }, .item q.items.head?)

def observeCore (q : Core) : Observable :=
  { size := q.items.length.toUInt64 }

def CoreInvariant (q : Core) : Prop :=
  0 < q.capacity ∧ q.items.length ≤ q.capacity

theorem inv_init_core (c : Config) : CoreInvariant (initCore c) := by
  simp only [CoreInvariant, initCore, List.length_nil]
  omega

theorem inv_step_core (q : Core) (op : Op) (h : CoreInvariant q) : CoreInvariant (stepCore q op).1 := by
  obtain ⟨hpos, hlen⟩ := h
  have htail : q.items.tail.length ≤ q.capacity := by simp; omega
  cases op with
  | tryPush v =>
    simp only [stepCore]
    split
    · exact ⟨hpos, by simp; omega⟩
    · exact ⟨hpos, hlen⟩
  | tryPop =>
    exact ⟨hpos, htail⟩

def mkSpec {State : Type} (wrap : Core → State) (unwrap : State → Core)
    (hwrap : ∀ c, unwrap (wrap c) = c) :
    StateMachineSpec Config State Op Reply Observable Unit where
  init c := .ok (wrap (initCore c))
  step s op :=
    let (q', r) := stepCore (unwrap s) op
    (wrap q', r)
  observe s := observeCore (unwrap s)
  Invariant s := CoreInvariant (unwrap s)
  inv_init c s h := by
    simp only [Except.ok.injEq] at h
    subst h
    rw [hwrap]
    exact inv_init_core c
  inv_step s op h := by
    dsimp only
    rw [hwrap]
    exact inv_step_core (unwrap s) op h
  init_ok := ⟨{ capacity := 1 }, wrap (initCore { capacity := 1 }), rfl⟩

end QueueBase
