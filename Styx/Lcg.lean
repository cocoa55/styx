namespace Styx.Lcg

/-- Knuth MMIX multiplier. -/
def mul : UInt64 := 6364136223846793005
/-- Knuth MMIX increment. -/
def inc : UInt64 := 1442695040888963407

/-- One LCG step: `s * mul + inc (mod 2^64)`. -/
@[export styx_lean_lcg_next]
def next (s : UInt64) : UInt64 := s * mul + inc

/-- `n`-fold application of `f`, tail-recursive. Generic in `f` so proofs never unfold LCG constants. -/
def iterate (f : UInt64 → UInt64) : Nat → UInt64 → UInt64
  | 0, s => s
  | n + 1, s => iterate f n (f s)

theorem iterate_add (f : UInt64 → UInt64) (m n : Nat) (s : UInt64) :
    iterate f (m + n) s = iterate f m (iterate f n s) := by
  induction n generalizing s with
  | zero => rfl
  | succ n ih => exact ih (f s)

/-- `n` LCG steps from `s`. -/
@[export styx_lean_lcg_iter]
def iter (n : UInt64) (s : UInt64) : UInt64 := iterate next n.toNat s

/-- Jumping ahead composes: `iter` is a monoid action of step counts. -/
theorem iter_add (m n : UInt64) (s : UInt64) :
    iterate next (m.toNat + n.toNat) s = iter m (iter n s) :=
  iterate_add next m.toNat n.toNat s

end Styx.Lcg
