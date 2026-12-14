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

end StyxTest.Range
