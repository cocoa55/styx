import Styx
import Styx.Audit

namespace StyxTest.Linearize

open Styx
open Styx.Linearize
open Styx.WireCodec

inductive RegOp where
  | put (v : Int64)
  | get
  deriving Repr, BEq, DecidableEq, WireCodec

structure RegConfig where
  initVal : Int64
  deriving Repr, BEq, DecidableEq, WireCodec

structure RegObs where
  val : Int64
  deriving Repr, BEq, DecidableEq, WireCodec

def regSpec : StateMachineSpec RegConfig Int64 RegOp Int64 RegObs Unit where
  init c := .ok c.initVal
  step s op := match op with
    | .put v => (v, 0)
    | .get => (s, s)
  observe s := { val := s }
  Invariant _ := True
  inv_init _ _ _ := trivial
  inv_step _ _ _ := trivial
  init_ok := ⟨{ initVal := 0 }, 0, rfl⟩

def isLinearizable {Op R O E : Type} : Verdict Op R O E → Bool
  | .linearizable _ => true
  | _ => false

def isNonLinearizable {Op R O E : Type} : Verdict Op R O E → Bool
  | .nonLinearizable _ => true
  | _ => false

def isUnknown {Op R O E : Type} : Verdict Op R O E → Bool
  | .unknown _ => true
  | _ => false

def isMalformed {Op R O E : Type} : Verdict Op R O E → Bool
  | .malformedHistory _ => true
  | _ => false

def isQuiescentMismatch {Op R O E : Type} : Verdict Op R O E → Bool
  | .nonLinearizable (.quiescentObserveMismatch _ _ _) => true
  | _ => false

def isInitExpectedReject {Op R O E : Type} : Verdict Op R O E → Bool
  | .nonLinearizable (.initExpectedReject _ _) => true
  | _ => false

def isInitUnexpectedReject {Op R O E : Type} : Verdict Op R O E → Bool
  | .nonLinearizable (.initUnexpectedReject _ _) => true
  | _ => false

def isInitObsMismatch {Op R O E : Type} : Verdict Op R O E → Bool
  | .nonLinearizable (.initObsMismatch _ _) => true
  | _ => false

def mitLinearizable : History RegConfig RegOp Int64 RegObs Unit :=
  { config := { initVal := 0 }
    outcome := .started { val := 0 }
      #[ #[ { invTs := 0, retTs := 100, op := .put 100, resp := 0 } ]
       , #[ { invTs := 25, retTs := 75, op := .get, resp := 100 } ]
       , #[ { invTs := 30, retTs := 60, op := .get, resp := 0 } ] ]
      { val := 100 } }

#guard isLinearizable (checkHistory regSpec mitLinearizable)

def mitIllegal : History RegConfig RegOp Int64 RegObs Unit :=
  { config := { initVal := 0 }
    outcome := .started { val := 0 }
      #[ #[ { invTs := 0, retTs := 100, op := .put 200, resp := 0 } ]
       , #[ { invTs := 10, retTs := 30, op := .get, resp := 200 } ]
       , #[ { invTs := 40, retTs := 90, op := .get, resp := 0 } ] ]
      { val := 200 } }

#guard isNonLinearizable (checkHistory regSpec mitIllegal)

def zeroDurationOk : History RegConfig RegOp Int64 RegObs Unit :=
  { config := { initVal := 0 }
    outcome := .started { val := 0 }
      #[ #[ { invTs := 0, retTs := 100, op := .put 100, resp := 0 } ]
       , #[ { invTs := 25, retTs := 75, op := .get, resp := 100 } ]
       , #[ { invTs := 30, retTs := 30, op := .get, resp := 0 } ]
       , #[ { invTs := 30, retTs := 30, op := .get, resp := 0 } ] ]
      { val := 100 } }

#guard isLinearizable (checkHistory regSpec zeroDurationOk)

def zeroDurationIllegal : History RegConfig RegOp Int64 RegObs Unit :=
  { config := { initVal := 0 }
    outcome := .started { val := 0 }
      #[ #[ { invTs := 0, retTs := 100, op := .put 200, resp := 0 } ]
       , #[ { invTs := 10, retTs := 10, op := .get, resp := 200 } ]
       , #[ { invTs := 10, retTs := 10, op := .get, resp := 200 } ]
       , #[ { invTs := 40, retTs := 90, op := .get, resp := 0 } ] ]
      { val := 200 } }

#guard isNonLinearizable (checkHistory regSpec zeroDurationIllegal)

def sameTickIntraThreadIllegal : History RegConfig RegOp Int64 RegObs Unit :=
  { config := { initVal := 0 }
    outcome := .started { val := 0 }
      #[ #[ { invTs := 10, retTs := 10, op := .put 7, resp := 0 }
          , { invTs := 10, retTs := 10, op := .get, resp := 0 } ] ]
      { val := 7 } }

#guard isNonLinearizable (checkHistory regSpec sameTickIntraThreadIllegal)

def nonUniqueDisambiguated : History RegConfig RegOp Int64 RegObs Unit :=
  { config := { initVal := 0 }
    outcome := .started { val := 0 }
      #[ #[ { invTs := 0, retTs := 10, op := .put 1, resp := 0 } ]
       , #[ { invTs := 0, retTs := 10, op := .put 2, resp := 0 } ] ]
      { val := 1 } }

#guard isLinearizable (checkHistory regSpec nonUniqueDisambiguated)

def quiescentObsWrong : History RegConfig RegOp Int64 RegObs Unit :=
  { config := { initVal := 0 }
    outcome := .started { val := 0 }
      #[ #[ { invTs := 0, retTs := 10, op := .put 1, resp := 0 } ]
       , #[ { invTs := 0, retTs := 10, op := .put 2, resp := 0 } ] ]
      { val := 3 } }

#guard isQuiescentMismatch (checkHistory regSpec quiescentObsWrong)

def spscOk : History Upstream.SpscQueue.Config Upstream.SpscQueue.Op Upstream.SpscQueue.Reply
    Upstream.SpscQueue.Observable Unit :=
  { config := { capacity := 2 }
    outcome := .started { size := 0, empty := true, capacity := 2 }
      #[ #[ { invTs := 0, retTs := 10, op := .tryPush 11, resp := .accepted true }
          , { invTs := 12, retTs := 22, op := .tryPush 22, resp := .accepted true } ]
       , #[ { invTs := 5, retTs := 15, op := .tryPop, resp := .item (some 11) }
          , { invTs := 16, retTs := 25, op := .tryPop, resp := .item (some 22) } ] ]
      { size := 0, empty := true, capacity := 2 } }

#guard isLinearizable (checkHistory Upstream.SpscQueue.spec spscOk)

def spscFifoBug : History Upstream.SpscQueue.Config Upstream.SpscQueue.Op Upstream.SpscQueue.Reply
    Upstream.SpscQueue.Observable Unit :=
  { config := { capacity := 2 }
    outcome := .started { size := 0, empty := true, capacity := 2 }
      #[ #[ { invTs := 0, retTs := 5, op := .tryPush 11, resp := .accepted true }
          , { invTs := 6, retTs := 10, op := .tryPush 22, resp := .accepted true } ]
       , #[ { invTs := 12, retTs := 15, op := .tryPop, resp := .item (some 22) }
          , { invTs := 16, retTs := 20, op := .tryPop, resp := .item (some 11) } ] ]
      { size := 0, empty := true, capacity := 2 } }

#guard isNonLinearizable (checkHistory Upstream.SpscQueue.spec spscFifoBug)

def spscDupPopBug : History Upstream.SpscQueue.Config Upstream.SpscQueue.Op Upstream.SpscQueue.Reply
    Upstream.SpscQueue.Observable Unit :=
  { config := { capacity := 2 }
    outcome := .started { size := 0, empty := true, capacity := 2 }
      #[ #[ { invTs := 0, retTs := 10, op := .tryPush 42, resp := .accepted true } ]
       , #[ { invTs := 5, retTs := 15, op := .tryPop, resp := .item (some 42) }
          , { invTs := 16, retTs := 20, op := .tryPop, resp := .item (some 42) } ] ]
      { size := 0, empty := true, capacity := 2 } }

#guard isNonLinearizable (checkHistory Upstream.SpscQueue.spec spscDupPopBug)

def rbRejectOk : History RingBuffer.Config RingBuffer.Op (Except RingBuffer.RingBufferError Int64)
    RingBuffer.Observable RingBuffer.InitError :=
  { config := { capacity := 0 }
    outcome := .rejected .zeroCapacity }

#guard isLinearizable (checkHistory RingBuffer.spec rbRejectOk)

def rbExpectedReject : History RingBuffer.Config RingBuffer.Op (Except RingBuffer.RingBufferError Int64)
    RingBuffer.Observable RingBuffer.InitError :=
  { config := { capacity := 0 }
    outcome := .started { size := 0, capacity := 0 } #[] { size := 0, capacity := 0 } }

#guard isInitExpectedReject (checkHistory RingBuffer.spec rbExpectedReject)

def rbUnexpectedReject : History RingBuffer.Config RingBuffer.Op (Except RingBuffer.RingBufferError Int64)
    RingBuffer.Observable RingBuffer.InitError :=
  { config := { capacity := 2 }
    outcome := .rejected .zeroCapacity }

#guard isInitUnexpectedReject (checkHistory RingBuffer.spec rbUnexpectedReject)

def rbBadInitObs : History RingBuffer.Config RingBuffer.Op (Except RingBuffer.RingBufferError Int64)
    RingBuffer.Observable RingBuffer.InitError :=
  { config := { capacity := 2 }
    outcome := .started { size := 1, capacity := 2 } #[] { size := 1, capacity := 2 } }

#guard isInitObsMismatch (checkHistory RingBuffer.spec rbBadInitObs)

def allocOk : History Allocator.Config Allocator.Op (Except Allocator.AllocError UInt32)
    Allocator.Observable Allocator.InitError :=
  { config := { poolSize := 64 }
    outcome := .started { liveBlocks := 0, liveBytes := 0 }
      #[ #[ { invTs := 0, retTs := 10, op := .alloc 16 8, resp := .ok 0 } ]
       , #[ { invTs := 0, retTs := 10, op := .alloc 16 8, resp := .ok 16 } ] ]
      { liveBlocks := 2, liveBytes := 32 } }

#guard isLinearizable (checkHistoryRelational Allocator.spec allocOk)

def allocOverlapBug : History Allocator.Config Allocator.Op (Except Allocator.AllocError UInt32)
    Allocator.Observable Allocator.InitError :=
  { config := { poolSize := 64 }
    outcome := .started { liveBlocks := 0, liveBytes := 0 }
      #[ #[ { invTs := 0, retTs := 10, op := .alloc 16 8, resp := .ok 0 } ]
       , #[ { invTs := 0, retTs := 10, op := .alloc 16 8, resp := .ok 8 } ] ]
      { liveBlocks := 2, liveBytes := 32 } }

#guard isNonLinearizable (checkHistoryRelational Allocator.spec allocOverlapBug)

def malformedInvGtRet : History RegConfig RegOp Int64 RegObs Unit :=
  { config := { initVal := 0 }
    outcome := .started { val := 0 }
      #[ #[ { invTs := 20, retTs := 10, op := .get, resp := 0 } ] ]
      { val := 0 } }

#guard isMalformed (checkHistory regSpec malformedInvGtRet)

def malformedNonMonotonic : History RegConfig RegOp Int64 RegObs Unit :=
  { config := { initVal := 0 }
    outcome := .started { val := 0 }
      #[ #[ { invTs := 10, retTs := 20, op := .get, resp := 0 }
          , { invTs := 15, retTs := 25, op := .get, resp := 0 } ] ]
      { val := 0 } }

#guard isMalformed (checkHistory regSpec malformedNonMonotonic)

#guard isUnknown (checkHistory regSpec mitLinearizable 1)

def emptyThreadsOk : History RegConfig RegOp Int64 RegObs Unit :=
  { config := { initVal := 5 }
    outcome := .started { val := 5 } #[] { val := 5 } }

def emptyOpsOk : History RegConfig RegOp Int64 RegObs Unit :=
  { config := { initVal := 5 }
    outcome := .started { val := 5 } #[#[], #[]] { val := 5 } }

def emptyOpsBadObs : History RegConfig RegOp Int64 RegObs Unit :=
  { config := { initVal := 5 }
    outcome := .started { val := 5 } #[#[], #[]] { val := 9 } }

#guard match checkHistory regSpec emptyThreadsOk 0 with | .linearizable w => w.isEmpty | _ => false
#guard match checkHistory regSpec emptyOpsOk 0 with | .linearizable w => w.isEmpty | _ => false
#guard match checkHistory regSpec emptyOpsBadObs 0 with
  | .nonLinearizable (.quiescentObserveMismatch w exp act) => w.isEmpty && exp == { val := 5 } && act == { val := 9 }
  | _ => false

def memo7ThreadsIllegal : History RegConfig RegOp Int64 RegObs Unit :=
  { config := { initVal := 0 }
    outcome := .started { val := 0 }
      #[ #[ { invTs := 0, retTs := 10, op := .put 1, resp := 0 } ]
       , #[ { invTs := 0, retTs := 10, op := .put 1, resp := 0 } ]
       , #[ { invTs := 0, retTs := 10, op := .put 1, resp := 0 } ]
       , #[ { invTs := 0, retTs := 10, op := .put 1, resp := 0 } ]
       , #[ { invTs := 0, retTs := 10, op := .put 1, resp := 0 } ]
       , #[ { invTs := 0, retTs := 10, op := .put 1, resp := 0 } ]
       , #[ { invTs := 0, retTs := 10, op := .put 1, resp := 0 }
          , { invTs := 20, retTs := 30, op := .get, resp := 999 } ] ]
      { val := 1 } }

#guard isNonLinearizable (checkHistory regSpec memo7ThreadsIllegal 500)

def samePosDiffStateBacktrack : History Upstream.SpscQueue.Config Upstream.SpscQueue.Op Upstream.SpscQueue.Reply
    Upstream.SpscQueue.Observable Unit :=
  { config := { capacity := 2 }
    outcome := .started { size := 0, empty := true, capacity := 2 }
      #[ #[ { invTs := 0, retTs := 10, op := .tryPush 1, resp := .accepted true } ]
       , #[ { invTs := 0, retTs := 10, op := .tryPush 2, resp := .accepted true }
          , { invTs := 15, retTs := 20, op := .tryPop, resp := .item (some 2) } ] ]
      { size := 1, empty := false, capacity := 2 } }

#guard isLinearizable (checkHistory Upstream.SpscQueue.spec samePosDiffStateBacktrack 200)

inductive TwoErr where
  | errA
  | errB
  deriving Repr, BEq, DecidableEq, WireCodec

def errSpec : StateMachineSpec Bool Unit Unit Unit Unit TwoErr where
  init b := if b then .error .errA else .ok ()
  step _ _ := ((), ())
  observe _ := ()
  Invariant _ := True
  inv_init _ _ _ := trivial
  inv_step _ _ _ := trivial
  init_ok := ⟨false, (), rfl⟩

def errMismatchHist : History Bool Unit Unit Unit TwoErr :=
  { config := true, outcome := .rejected .errB }

#guard match checkHistory errSpec errMismatchHist with
  | .nonLinearizable (.initRejectedMismatch .errA .errB) => true
  | _ => false

#guard match checkHistory Upstream.SpscQueue.spec spscFifoBug with
  | .nonLinearizable (.stuckAtFrontier pref obs ready) =>
    pref.size == 2 && obs == { size := 2, empty := false, capacity := 2 } &&
      ready.size == 1 && ready[0]?.map (·.expected) == some (some (.item (some 11)))
  | _ => false

#guard match checkHistoryRelational Allocator.spec allocOverlapBug with
  | .nonLinearizable (.stuckAtFrontier pref obs ready) =>
    pref.size == 1 && obs == { liveBlocks := 1, liveBytes := 16 } &&
      ready.size == 1 &&
      match ready[0]? with
      | some rf => rf.expected.isNone
      | none => false
  | _ => false

structure NoEqState where
  v : Int64

def noEqSpec : StateMachineSpec RegConfig NoEqState RegOp Int64 RegObs Unit where
  init c := .ok { v := c.initVal }
  step s op := match op with
    | .put x => ({ v := x }, 0)
    | .get => (s, s.v)
  observe s := { val := s.v }
  Invariant _ := True
  inv_init _ _ _ := trivial
  inv_step _ _ _ := trivial
  init_ok := ⟨{ initVal := 0 }, { v := 0 }, rfl⟩

#guard isLinearizable (checkHistory noEqSpec mitLinearizable 1000)
#guard isNonLinearizable (checkHistory noEqSpec mitIllegal 1000)

def decodeErr {α : Type} : Except String α → Bool
  | .error _ => true
  | .ok _ => false

def roundTripOk {Config Op Response Observable InitErr : Type}
    [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
    [BEq Config] [BEq Op] [BEq Response] [BEq Observable] [BEq InitErr]
    (h : History Config Op Response Observable InitErr) : Bool :=
  match decodeHistory (Config := Config) (Op := Op) (Response := Response)
      (Observable := Observable) (InitErr := InitErr) (encodeHistory h) with
  | .ok h' => h == h'
  | .error _ => false

#guard roundTripOk mitLinearizable
#guard roundTripOk spscOk
#guard roundTripOk emptyThreadsOk

def distinctWritesRbOk : History RingBuffer.Config RingBuffer.Op (Except RingBuffer.RingBufferError Int64)
    RingBuffer.Observable RingBuffer.InitError :=
  { config := { capacity := 6 }
    outcome := .started { size := 0, capacity := 6 }
      #[ #[ { invTs := 0, retTs := 20, op := .push 1, resp := .ok 0 } ]
       , #[ { invTs := 0, retTs := 20, op := .push 2, resp := .ok 0 } ]
       , #[ { invTs := 0, retTs := 20, op := .push 3, resp := .ok 0 } ]
       , #[ { invTs := 0, retTs := 20, op := .push 4, resp := .ok 0 } ]
       , #[ { invTs := 0, retTs := 20, op := .push 5, resp := .ok 0 } ]
       , #[ { invTs := 25, retTs := 30, op := .pop, resp := .ok 3 }
          , { invTs := 31, retTs := 35, op := .pop, resp := .ok 5 } ] ]
      { size := 3, capacity := 6 } }

#guard isLinearizable (checkHistory RingBuffer.spec distinctWritesRbOk 2000)

def inboxOk : History Inbox.Config Inbox.Op Inbox.Reply Inbox.Observable Inbox.InitError :=
  { config := { capacity := 2 }
    outcome := .started { size := 0, topics := [], bytes := 0 }
      #[ #[ { invTs := 0, retTs := 10, op := .post "a" [⟨#[1, 2]⟩], resp := .posted 1 } ]
       , #[ { invTs := 5, retTs := 15, op := .take, resp := .message "a" ⟨#[1, 2]⟩ } ] ]
      { size := 0, topics := [], bytes := 0 } }

def inboxBug : History Inbox.Config Inbox.Op Inbox.Reply Inbox.Observable Inbox.InitError :=
  { config := { capacity := 2 }
    outcome := .started { size := 0, topics := [], bytes := 0 }
      #[ #[ { invTs := 0, retTs := 10, op := .post "a" [⟨#[1, 2]⟩], resp := .posted 1 } ]
       , #[ { invTs := 5, retTs := 15, op := .take, resp := .message "b" ⟨#[1, 2]⟩ } ] ]
      { size := 0, topics := [], bytes := 0 } }

#guard isLinearizable (checkHistory Inbox.spec inboxOk 500)
#guard isNonLinearizable (checkHistory Inbox.spec inboxBug 500)

def verdictHead? (r : Option ByteArray) : Option UInt8 :=
  r.bind fun b => b.data[0]?

#guard verdictHead? (checkHistoryBytes RingBuffer.spec ⟨(encodeHistory rbRejectOk).toArray⟩ 1000) == some 0
#guard (checkHistoryBytes RingBuffer.spec ⟨(encodeHistory rbRejectOk).toArray⟩ 1000).map (·.size) == some 5
#guard decodeErr (decodeHistory (Config := RegConfig) (Op := RegOp) (Response := Int64) (Observable := RegObs) (InitErr := Unit)
  (encode ({ initVal := 0 } : RegConfig) ++ [9]))
#guard decodeErr (decodeHistory (Config := RegConfig) (Op := RegOp) (Response := Int64) (Observable := RegObs) (InitErr := Unit)
  (encode ({ initVal := 0 } : RegConfig) ++ [0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 255, 255, 255]))
#guard decodeErr (decodeHistory (Config := RegConfig) (Op := RegOp) (Response := Int64) (Observable := RegObs) (InitErr := Unit)
  (encode ({ initVal := 0 } : RegConfig) ++ [0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 255, 255, 255, 255]))
#guard decodeErr (decodeHistory (Config := RegConfig) (Op := RegOp) (Response := Int64) (Observable := RegObs) (InitErr := Unit)
  (encodeHistory mitLinearizable ++ [0]))
#guard decodeErr (decodeHistory (Config := RingBuffer.Config) (Op := RingBuffer.Op)
  (Response := Except RingBuffer.RingBufferError Int64) (Observable := RingBuffer.Observable)
  (InitErr := RingBuffer.InitError) (encodeHistory rbRejectOk ++ [0]))
#guard decodeErr (decodeHistory (Config := RegConfig) (Op := RegOp) (Response := Int64) (Observable := RegObs) (InitErr := Unit)
  [])

def allocMemo7ThreadsIllegal : History Allocator.Config Allocator.Op (Except Allocator.AllocError UInt32)
    Allocator.Observable Allocator.InitError :=
  { config := { poolSize := 64 }
    outcome := .started { liveBlocks := 0, liveBytes := 0 }
      #[ #[ { invTs := 0, retTs := 10, op := .alloc 4 4, resp := .ok 0 } ]
       , #[ { invTs := 0, retTs := 10, op := .alloc 4 4, resp := .ok 4 } ]
       , #[ { invTs := 0, retTs := 10, op := .alloc 4 4, resp := .ok 8 } ]
       , #[ { invTs := 0, retTs := 10, op := .alloc 4 4, resp := .ok 12 } ]
       , #[ { invTs := 0, retTs := 10, op := .alloc 4 4, resp := .ok 16 } ]
       , #[ { invTs := 0, retTs := 10, op := .alloc 4 4, resp := .ok 20 } ]
       , #[ { invTs := 0, retTs := 10, op := .alloc 4 4, resp := .ok 24 }
          , { invTs := 20, retTs := 30, op := .alloc 4 4, resp := .ok 0 } ] ]
      { liveBlocks := 8, liveBytes := 32 } }

#guard isNonLinearizable (checkHistoryRelational Allocator.spec allocMemo7ThreadsIllegal 600)

structure EqOnlyState where
  v : Int64
  deriving BEq

def eqOnlySpec : StateMachineSpec RegConfig EqOnlyState RegOp Int64 RegObs Unit where
  init c := .ok { v := c.initVal }
  step s op := match op with
    | .put x => ({ v := x }, 0)
    | .get => (s, s.v)
  observe s := { val := s.v }
  Invariant _ := True
  inv_init _ _ _ := trivial
  inv_step _ _ _ := trivial
  init_ok := ⟨{ initVal := 0 }, { v := 0 }, rfl⟩

#guard isLinearizable (checkHistory eqOnlySpec mitLinearizable 1000)
#guard isNonLinearizable (checkHistory eqOnlySpec memo7ThreadsIllegal 500)

def verdictRoundTripOk {Op Response Observable InitErr : Type}
    [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
    [BEq Op] [BEq Response] [BEq Observable] [BEq InitErr]
    (v : Verdict Op Response Observable InitErr) : Bool :=
  match decodeVerdict (Op := Op) (Response := Response) (Observable := Observable)
      (InitErr := InitErr) (encodeVerdict v) with
  | .ok v' => v == v'
  | .error _ => false

#guard verdictRoundTripOk (checkHistory Upstream.SpscQueue.spec spscOk 1000)
#guard verdictRoundTripOk (checkHistory Upstream.SpscQueue.spec spscFifoBug 1000)
#guard verdictRoundTripOk (checkHistory regSpec quiescentObsWrong 1000)
#guard verdictRoundTripOk (checkHistory errSpec errMismatchHist 1000)
#guard verdictRoundTripOk (checkHistory regSpec malformedInvGtRet 1000)
#guard verdictRoundTripOk (checkHistory regSpec mitLinearizable 1)
#guard verdictRoundTripOk (checkHistory noEqSpec memo7ThreadsIllegal 12)
#guard verdictRoundTripOk (checkHistory eqOnlySpec memo7ThreadsIllegal 12)
#guard verdictRoundTripOk (checkHistory regSpec memo7ThreadsIllegal 12)

#guard match checkHistory regSpec memo7ThreadsIllegal 12 with
  | .unknown d =>
    d.maxSteps == 12 && d.stepsExecuted == 12 && d.totalOps == 8 &&
      d.statesVisited > 0 && d.hasStateEq && d.hasStateHash &&
      d.bestPrefix.size == 7 && d.obsAtPrefix == { val := 1 }
  | _ => false

#guard match checkHistory eqOnlySpec memo7ThreadsIllegal 12 with
  | .unknown d =>
    d.maxSteps == 12 && d.stepsExecuted == 12 && d.totalOps == 8 &&
      d.statesVisited > 0 && d.hasStateEq && !d.hasStateHash &&
      d.bestPrefix.size == 7 && d.obsAtPrefix == { val := 1 }
  | _ => false

#guard match checkHistory noEqSpec memo7ThreadsIllegal 12 with
  | .unknown d =>
    d.maxSteps == 12 && d.stepsExecuted == 12 && d.totalOps == 8 &&
      d.statesVisited == 0 && !d.hasStateEq && !d.hasStateHash &&
      d.bestPrefix.size == 7 && d.obsAtPrefix == { val := 1 }
  | _ => false

#guard match checkHistory regSpec mitLinearizable 1 with
  | .unknown d =>
    d.maxSteps == 1 && d.stepsExecuted == 1 && d.totalOps == 3 &&
      d.statesVisited == 1 && d.hasStateEq && d.hasStateHash &&
      d.bestPrefix.size == 1 && d.obsAtPrefix == { val := 100 }
  | _ => false

#guard decodeErr (decodeVerdict (Op := RegOp) (Response := Int64) (Observable := RegObs) (InitErr := Unit) [2])
#guard decodeErr (decodeVerdict (Op := RegOp) (Response := Int64) (Observable := RegObs) (InitErr := Unit)
  (encodeVerdict (checkHistory regSpec memo7ThreadsIllegal 12) ++ [0]))

#guard verdictHead? (checkHistoryBytes Upstream.SpscQueue.spec ⟨(encodeHistory spscOk).toArray⟩ 1000) == some 0
#guard (checkHistoryBytes Upstream.SpscQueue.spec ⟨(encodeHistory spscOk).toArray⟩ 1000).map (·.size) == some 37
#guard verdictHead? (checkHistoryBytes Upstream.SpscQueue.spec ⟨(encodeHistory spscFifoBug).toArray⟩ 1000) == some 1
#guard verdictHead? (checkHistoryRelationalBytes Allocator.spec ⟨(encodeHistory allocOk).toArray⟩ 1000) == some 0
#guard verdictHead? (checkHistoryRelationalBytes Allocator.spec ⟨(encodeHistory allocOverlapBug).toArray⟩ 1000) == some 1

def seq3Ok : History RegConfig RegOp Int64 RegObs Unit :=
  { config := { initVal := 0 }
    outcome := .started { val := 0 }
      #[ #[ { invTs := 0, retTs := 10, op := .put 11, resp := 0 } ]
       , #[ { invTs := 11, retTs := 20, op := .put 22, resp := 0 } ]
       , #[ { invTs := 21, retTs := 30, op := .get, resp := 22 } ] ]
      { val := 22 } }

#guard isLinearizable (checkHistory regSpec seq3Ok 3)
#guard isLinearizable (checkHistory noEqSpec seq3Ok 3)
#guard match checkHistory regSpec seq3Ok 2 with
  | .unknown d => d.stepsExecuted == 2 && d.totalOps == 3 && d.bestPrefix.size < 3 && d.bestPrefix.size == 2 && d.obsAtPrefix == { val := 22 }
  | _ => false
#guard match checkHistory noEqSpec seq3Ok 2 with
  | .unknown d => d.stepsExecuted == 2 && d.totalOps == 3 && d.bestPrefix.size < 3 && d.bestPrefix.size == 2 && d.obsAtPrefix == { val := 22 }
  | _ => false

#guard match checkHistory regSpec quiescentObsWrong 2 with
  | .unknown d => d.stepsExecuted == 2 && d.totalOps == 2 && d.bestPrefix.size == 2 && d.obsAtPrefix == { val := 2 }
  | _ => false
#guard match checkHistory regSpec quiescentObsWrong 3 with
  | .unknown d => d.stepsExecuted == 3 && d.totalOps == 2 && d.bestPrefix.size == 2 && d.obsAtPrefix == { val := 2 }
  | _ => false
#guard isQuiescentMismatch (checkHistory regSpec quiescentObsWrong 10)

#guard match checkHistory regSpec nonUniqueDisambiguated 2 with
  | .unknown d => d.stepsExecuted == 2 && d.totalOps == 2 && d.bestPrefix.size == 2 && d.obsAtPrefix == { val := 2 }
  | _ => false
#guard isLinearizable (checkHistory regSpec nonUniqueDisambiguated 4)

def singleQuiescentWrong : History RegConfig RegOp Int64 RegObs Unit :=
  { config := { initVal := 0 }
    outcome := .started { val := 0 }
      #[ #[ { invTs := 0, retTs := 10, op := .put 7, resp := 0 } ] ]
      { val := 99 } }

#guard isQuiescentMismatch (checkHistory regSpec singleQuiescentWrong 1)

structure HashOnlyState where
  v : Int64
  deriving Hashable

def hashOnlySpec : StateMachineSpec RegConfig HashOnlyState RegOp Int64 RegObs Unit where
  init c := .ok { v := c.initVal }
  step s op := match op with
    | .put x => ({ v := x }, 0)
    | .get => (s, s.v)
  observe s := { val := s.v }
  Invariant _ := True
  inv_init _ _ _ := trivial
  inv_step _ _ _ := trivial
  init_ok := ⟨{ initVal := 0 }, { v := 0 }, rfl⟩

#guard match checkHistory hashOnlySpec memo7ThreadsIllegal 12 with
  | .unknown d =>
    d.maxSteps == 12 && d.stepsExecuted == 12 && d.totalOps == 8 &&
      d.statesVisited == 0 && !d.hasStateEq && d.hasStateHash &&
      d.bestPrefix.size == 7 && d.obsAtPrefix == { val := 1 }
  | _ => false

def noEqRelSpec : RelationalSpec RegConfig NoEqState RegOp Int64 RegObs Unit where
  init c := .ok { v := c.initVal }
  check s op resp := match op with
    | .put x => if resp == 0 then some { v := x } else none
    | .get => if resp == s.v then some s else none
  observe s := { val := s.v }
  Invariant _ := True
  inv_init _ _ _ := trivial
  inv_check _ _ _ _ _ _ := trivial
  init_ok := ⟨{ initVal := 0 }, { v := 0 }, rfl⟩

def eqOnlyRelSpec : RelationalSpec RegConfig EqOnlyState RegOp Int64 RegObs Unit where
  init c := .ok { v := c.initVal }
  check s op resp := match op with
    | .put x => if resp == 0 then some { v := x } else none
    | .get => if resp == s.v then some s else none
  observe s := { val := s.v }
  Invariant _ := True
  inv_init _ _ _ := trivial
  inv_check _ _ _ _ _ _ := trivial
  init_ok := ⟨{ initVal := 0 }, { v := 0 }, rfl⟩

#guard isLinearizable (checkHistoryRelational noEqRelSpec mitLinearizable 1000)
#guard isNonLinearizable (checkHistoryRelational noEqRelSpec mitIllegal 1000)
#guard match checkHistoryRelational noEqRelSpec memo7ThreadsIllegal 12 with
  | .unknown d =>
    d.maxSteps == 12 && d.stepsExecuted == 12 && d.totalOps == 8 &&
      d.statesVisited == 0 && !d.hasStateEq && !d.hasStateHash &&
      d.bestPrefix.size == 7 && d.obsAtPrefix == { val := 1 }
  | _ => false
#guard match checkHistoryRelational eqOnlyRelSpec memo7ThreadsIllegal 12 with
  | .unknown d =>
    d.maxSteps == 12 && d.stepsExecuted == 12 && d.totalOps == 8 &&
      d.statesVisited > 0 && d.hasStateEq && !d.hasStateHash &&
      d.bestPrefix.size == 7 && d.obsAtPrefix == { val := 1 }
  | _ => false
#guard verdictRoundTripOk (checkHistoryRelational noEqRelSpec memo7ThreadsIllegal 12)
#guard verdictRoundTripOk (checkHistoryRelational eqOnlyRelSpec memo7ThreadsIllegal 12)
#guard verdictHead? (checkHistoryRelationalBytes noEqRelSpec ⟨(encodeHistory memo7ThreadsIllegal).toArray⟩ 12) == some 2

#styx_audit Styx.Linearize.checkHistory
#styx_audit Styx.Linearize.checkHistory_sound
#styx_audit Styx.Linearize.checkHistoryRelational
#styx_audit Styx.Linearize.checkHistoryRelational_sound
#styx_audit Styx.Linearize.checkHistoryBytes
#styx_audit Styx.Linearize.checkHistoryRelationalBytes
#styx_audit Styx.Linearize.decodeHistory_encodeHistory
#styx_audit Styx.Linearize.decodeVerdict_encodeVerdict
#styx_audit Styx.Allocator.spec
#styx_audit Styx.Inbox.spec

end StyxTest.Linearize
