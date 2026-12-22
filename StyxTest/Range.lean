import Styx
import Styx.Deriving

namespace StyxTest.Range

structure Cfg where
  cap : UInt16
  delta : Int8
  name : String
  items : List UInt8
  bytes : ByteArray

attribute [cpp_range(1, 64)] Cfg.cap
attribute [cpp_range(-3, 3)] Cfg.delta
attribute [cpp_range(2, 40)] Cfg.items
attribute [cpp_range(0, 9)] Cfg.bytes

run_meta do
  let env ← Lean.getEnv
  unless Styx.Range.get? env ``Cfg.cap == some (1, 64) && Styx.Range.get? env ``Cfg.delta == some (-3, 3) &&
      Styx.Range.get? env ``Cfg.items == some (2, 40) && Styx.Range.get? env ``Cfg.bytes == some (0, 9) &&
      Styx.Range.get? env ``Cfg.name == none do
    Lean.throwError "cpp_range bounds were not recorded"

/-- error: cpp_range: min 5 is greater than max 4 -/
#guard_msgs in attribute [cpp_range(5, 4)] Cfg.cap

/-- error: cpp_range: [0, 70000] is outside the range of `UInt16` -/
#guard_msgs in attribute [cpp_range(0, 70000)] Cfg.cap

/-- error: cpp_range: `StyxTest.Range.Cfg.name` has type `String`, not a fixed-width integer or a List/Array/ByteArray -/
#guard_msgs in attribute [cpp_range(0, 1)] Cfg.name

/-- error: cpp_range: [-1, 3] is outside the range of `List` -/
#guard_msgs in attribute [cpp_range(-1, 3)] Cfg.items

def notAField : UInt8 := 0

/-- error: cpp_range: `StyxTest.Range.notAField` is not a structure field -/
#guard_msgs in attribute [cpp_range(0, 1)] notAField

inductive Op where
  | put (key : UInt8) (vals : List UInt16)
  | name (s : String)
  | reset

cpp_range Op.put key (0, 7)
cpp_range Op.put vals (1, 4)

run_meta do
  let env ← Lean.getEnv
  unless Styx.Range.get? env (``Op.put ++ `key) == some (0, 7) &&
      Styx.Range.get? env (``Op.put ++ `vals) == some (1, 4) do
    Lean.throwError "cpp_range constructor bounds were not recorded"

/-- error: cpp_range: `StyxTest.Range.Op.put` has no field `other` -/
#guard_msgs in cpp_range Op.put other (0, 1)

/-- error: cpp_range: `StyxTest.Range.Op.name` field `s` has type `String`, not a fixed-width integer or a List/Array/ByteArray -/
#guard_msgs in cpp_range Op.name s (0, 1)

/-- error: cpp_range: [0, 300] is outside the range of `UInt8` -/
#guard_msgs in cpp_range Op.put key (0, 300)

/-- error: cpp_range: `StyxTest.Range.notAField` is not a constructor -/
#guard_msgs in cpp_range notAField x (0, 1)

cpp_weight Op.name 5
cpp_favor Op.put key [7, 0]
cpp_favor Cfg delta [-3, 2]

run_meta do
  let env ← Lean.getEnv
  unless Styx.Range.weight? env ``Op.name == some 5 && Styx.Range.weight? env ``Op.reset == none &&
      Styx.Range.favored? env (``Op.put ++ `key) == some [7, 0] &&
      Styx.Range.favored? env ``Cfg.delta == some [-3, 2] do
    Lean.throwError "cpp_weight or cpp_favor was not recorded"

/-- error: cpp_weight: weight 0 is not between 1 and 1000 -/
#guard_msgs in cpp_weight Op.reset 0

/-- error: cpp_weight: `StyxTest.Range.Cfg` has only one constructor -/
#guard_msgs in cpp_weight Cfg.mk 2

/-- error: cpp_weight: `StyxTest.Range.notAField` is not a constructor -/
#guard_msgs in cpp_weight notAField 2

/-- error: cpp_favor: 300 is outside the range of `UInt8` -/
#guard_msgs in cpp_favor Op.put key [300]

/-- error: cpp_favor: `StyxTest.Range.Op.name` field `s` has type `String`, not a fixed-width integer -/
#guard_msgs in cpp_favor Op.name s [1]

/-- error: cpp_favor: `StyxTest.Range.Op.put` has no field `other` -/
#guard_msgs in cpp_favor Op.put other [1]

/-- error: cpp_favor: `StyxTest.Range.notAField` is not a constructor or a structure -/
#guard_msgs in cpp_favor notAField x [1]

end StyxTest.Range
