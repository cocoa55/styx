import Styx

namespace StyxTest.Stream

open Styx

def rules : StreamRules Nat Nat where
  verdict n := if n < 10 then .strict else if n < 20 then .lenient else .invalid
  exact n out := out == n
  loose n out := out % 10 == n % 10
  closes n := n == 5

#guard rules.accepts false [1, 2] [1, 2] false
#guard !rules.accepts false [1, 2] [1, 3] false
#guard !rules.accepts false [1, 2] [1] true
#guard rules.accepts true [1, 2] [1] true
#guard rules.accepts false [1, 25] [1] true
#guard !rules.accepts false [1, 25] [1, 25] false
#guard rules.accepts false [12, 3] [2, 3] false
#guard rules.accepts false [12, 3] [] true
#guard rules.accepts false [5, 3] [5] false
#guard !rules.accepts false [5, 3] [5, 3] false
#guard !rules.accepts false [1] [1, 1] false
#guard !rules.accepts false [1] [1] true
#guard Verdict.all [.strict, .lenient, .strict] == .lenient
#guard Verdict.all [.lenient, .invalid] == .invalid

end StyxTest.Stream
