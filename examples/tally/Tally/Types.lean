module

public import Styx.Spec
meta import Styx.Deriving

@[expose] public section

namespace Tally

open Styx

structure Config where
  limit : UInt16
  deriving Repr, BEq, WireCodec

attribute [cpp_range(1, 40)] Config.limit

structure Batch where
  items : List UInt16
  deriving Repr, BEq, WireCodec

attribute [cpp_range(1, 3)] Batch.items

inductive Op where
  | add (n : UInt16)
  | addAll (b : Batch)
  | reset
  deriving Repr, BEq, WireCodec

cpp_range Op.add n (0, 600)

inductive Overflow where
  | overflow
  deriving Repr, BEq, WireCodec

end Tally
