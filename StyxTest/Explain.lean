import Styx

namespace StyxTest.Explain

open Styx
open Styx.Explain
open Styx.Linearize

def containsSub (haystack needle : String) : Bool :=
  (haystack.splitOn needle).length > 1

#guard prettyBytes "{ method := [71, 69, 84], url := [47, 97, 47, 98] }" == "{ method := \"GET\", url := \"/a/b\" }"
#guard prettyBytes "v := [104, 0, 9, 200, 13, 10]" == "v := \"h\\x00\\t\\xc8\\r\\n\""
#guard prettyBytes "xs := [100], ys := [1, 2, 3], e := [], big := [300, 65, 66]" ==
  "xs := [100], ys := [1, 2, 3], e := [], big := [300, 65, 66]"
#guard prettyBytes "[[65, 66, 67], [1, 2, 3]]" == "[\"ABC\", [1, 2, 3]]"

def spscFifoExplain : String :=
  let h : History Upstream.SpscQueue.Config Upstream.SpscQueue.Op Upstream.SpscQueue.Reply
      Upstream.SpscQueue.Observable Unit :=
    { config := { capacity := 2 }
      outcome := .started { size := 0, empty := true, capacity := 2 }
        #[ #[ { invTs := 0, retTs := 5, op := .tryPush 11, resp := .accepted true }
            , { invTs := 6, retTs := 10, op := .tryPush 22, resp := .accepted true } ]
         , #[ { invTs := 12, retTs := 15, op := .tryPop, resp := .item (some 22) }
            , { invTs := 16, retTs := 20, op := .tryPop, resp := .item (some 11) } ] ]
        { size := 0, empty := true, capacity := 2 } }
  explainHistory Upstream.SpscQueue.spec (encodeHistory h) 1000

#guard containsSub spscFifoExplain "verdict: NOT linearizable"
#guard containsSub spscFifoExplain "longest valid prefix (2 op(s)): T0#0 -> T0#1"
#guard containsSub spscFifoExplain "stuck frontier"
#guard containsSub spscFifoExplain "T1#0"
#guard containsSub spscFifoExplain "<-- blocks linearization"

def allocOverlapExplain : String :=
  let h : History Allocator.Config Allocator.Op (Except Allocator.AllocError UInt32)
      Allocator.Observable Allocator.InitError :=
    { config := { poolSize := 64 }
      outcome := .started { liveBlocks := 0, liveBytes := 0 }
        #[ #[ { invTs := 0, retTs := 10, op := .alloc 16 8, resp := .ok 0 } ]
         , #[ { invTs := 0, retTs := 10, op := .alloc 16 8, resp := .ok 8 } ] ]
        { liveBlocks := 2, liveBytes := 32 } }
  explainHistoryRelational Allocator.spec (encodeHistory h) 1000

#guard containsSub allocOverlapExplain "verdict: NOT linearizable"
#guard containsSub allocOverlapExplain "REJECTED by check(state, op, resp)"
#guard containsSub allocOverlapExplain "<-- blocks linearization"

def quiescentExplain : String :=
  let h : History RingBuffer.Config RingBuffer.Op (Except RingBuffer.RingBufferError Int64)
      RingBuffer.Observable RingBuffer.InitError :=
    { config := { capacity := 2 }
      outcome := .started { size := 0, capacity := 2 }
        #[ #[ { invTs := 0, retTs := 10, op := .push 7, resp := .ok 0 } ] ]
        { size := 0, capacity := 2 } }
  explainHistory RingBuffer.spec (encodeHistory h) 1000

#guard containsSub quiescentExplain "quiescent observe mismatch"
#guard containsSub quiescentExplain "all 1 op(s) linearized: T0#0"

def spscOkExplain : String :=
  let h : History Upstream.SpscQueue.Config Upstream.SpscQueue.Op Upstream.SpscQueue.Reply
      Upstream.SpscQueue.Observable Unit :=
    { config := { capacity := 2 }
      outcome := .started { size := 0, empty := true, capacity := 2 }
        #[ #[ { invTs := 0, retTs := 5, op := .tryPush 11, resp := .accepted true } ]
         , #[ { invTs := 2, retTs := 8, op := .tryPop, resp := .item (some 11) } ] ]
        { size := 0, empty := true, capacity := 2 } }
  explainHistory Upstream.SpscQueue.spec (encodeHistory h) 1000

#guard containsSub spscOkExplain "verdict: linearizable"
#guard containsSub spscOkExplain "witness: T0#0 -> T1#0"

def spscUnknownExplain : String :=
  let h : History Upstream.SpscQueue.Config Upstream.SpscQueue.Op Upstream.SpscQueue.Reply
      Upstream.SpscQueue.Observable Unit :=
    { config := { capacity := 2 }
      outcome := .started { size := 0, empty := true, capacity := 2 }
        #[ #[ { invTs := 0, retTs := 5, op := .tryPush 11, resp := .accepted true } ] ]
        { size := 1, empty := false, capacity := 2 } }
  explainHistory Upstream.SpscQueue.spec (encodeHistory h) 0

#guard containsSub spscUnknownExplain "verdict: unknown (step budget 0 exhausted)"

def malformedBarExplain : String :=
  let h : History RingBuffer.Config RingBuffer.Op (Except RingBuffer.RingBufferError Int64)
      RingBuffer.Observable RingBuffer.InitError :=
    { config := { capacity := 2 }
      outcome := .started { size := 0, capacity := 2 }
        #[ #[ { invTs := 20, retTs := 5, op := .push 1, resp := .ok 0 }
            , { invTs := 10, retTs := 15, op := .pop, resp := .ok 1 } ] ]
        { size := 0, capacity := 2 } }
  explainHistory RingBuffer.spec (encodeHistory h) 1000

#guard containsSub malformedBarExplain "verdict: malformed history"
#guard containsSub malformedBarExplain "!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!"

#guard renderBar 8 10 10 10 10 == "|......."
#guard renderBar 2 0 10 0 10 == "[==]"
#guard renderBar 6 0 10 8 2 == "!!!!!!"

def rbRejectedOkExplain : String :=
  let h : History RingBuffer.Config RingBuffer.Op (Except RingBuffer.RingBufferError Int64)
      RingBuffer.Observable RingBuffer.InitError :=
    { config := { capacity := 0 }, outcome := .rejected .zeroCapacity }
  explainHistory RingBuffer.spec (encodeHistory h) 1000

#guard containsSub rbRejectedOkExplain "verdict: linearizable"
#guard containsSub rbRejectedOkExplain "witness: (empty)"

def rbExpectedRejectExplain : String :=
  let h : History RingBuffer.Config RingBuffer.Op (Except RingBuffer.RingBufferError Int64)
      RingBuffer.Observable RingBuffer.InitError :=
    { config := { capacity := 0 }
      outcome := .started { size := 0, capacity := 0 } #[] { size := 0, capacity := 0 } }
  explainHistory RingBuffer.spec (encodeHistory h) 1000

#guard containsSub rbExpectedRejectExplain "verdict: NOT linearizable"
#guard containsSub rbExpectedRejectExplain "init  spec  rejected"

def rbUnexpectedRejectExplain : String :=
  let h : History RingBuffer.Config RingBuffer.Op (Except RingBuffer.RingBufferError Int64)
      RingBuffer.Observable RingBuffer.InitError :=
    { config := { capacity := 2 }, outcome := .rejected .zeroCapacity }
  explainHistory RingBuffer.spec (encodeHistory h) 1000

#guard containsSub rbUnexpectedRejectExplain "verdict: NOT linearizable"
#guard containsSub rbUnexpectedRejectExplain "impl  rejected"

def rbInitObsExplain : String :=
  let h : History RingBuffer.Config RingBuffer.Op (Except RingBuffer.RingBufferError Int64)
      RingBuffer.Observable RingBuffer.InitError :=
    { config := { capacity := 2 }
      outcome := .started { size := 1, capacity := 2 } #[] { size := 1, capacity := 2 } }
  explainHistory RingBuffer.spec (encodeHistory h) 1000

#guard containsSub rbInitObsExplain "verdict: NOT linearizable"
#guard containsSub rbInitObsExplain "init  spec  observe"

inductive PairErr where
  | errA
  | errB
  deriving Repr, BEq, DecidableEq, WireCodec

structure ByteOp where
  b : UInt8
  deriving Repr, BEq, DecidableEq, WireCodec

instance : SpecInput ByteOp where
  input o := [o.b, 65]

def pairErrSpec : StateMachineSpec Bool Unit ByteOp UInt8 Unit PairErr where
  init flag := if flag then .error .errA else .ok ()
  step _ op := ((), op.b)
  observe _ := ()
  Invariant _ := True
  inv_init _ _ _ := trivial
  inv_step _ _ _ := trivial
  init_ok := ⟨false, (), rfl⟩

def pairErrMismatchExplain : String :=
  let h : History Bool ByteOp UInt8 Unit PairErr :=
    { config := true, outcome := .rejected .errB }
  explainHistory pairErrSpec (encodeHistory h) 1000

#guard containsSub pairErrMismatchExplain "rejected"
#guard containsSub pairErrMismatchExplain "<-- diverges"

def specInputHistoryExplain : String :=
  let h : History Bool ByteOp UInt8 Unit PairErr :=
    { config := false
      outcome := .started ()
        #[ #[ { invTs := 0, retTs := 5, op := { b := 66 }, resp := 99 } ] ]
        () }
  explainHistory pairErrSpec (encodeHistory h) 1000

#guard containsSub specInputHistoryExplain "input \"BA\""
#guard containsSub specInputHistoryExplain "<-- blocks linearization"

#guard containsSub (explainHistory RingBuffer.spec [] 100) "cannot decode history"

end StyxTest.Explain
