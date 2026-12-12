extends "res://addons/gut/test.gd"

func test_fill_accumulator_charges_emits_signals_and_drains():
	var acc = FillAccumulator.new()
	acc.process_callback = FillAccumulator.PROCESS_MANUAL
	acc.set_fill_sec(0.5)
	acc.set_drain_sec(0.25)
	acc.fill_acceleration = 64.0
	acc.drain_acceleration = 64.0
	acc.error_doubling_distance = 100.0

	var counts = {"started": 0, "filled": 0, "emptied": 0, "changed": 0}
	acc.fill_started.connect(func(): counts["started"] += 1)
	acc.filled.connect(func(): counts["filled"] += 1)
	acc.emptied.connect(func(): counts["emptied"] += 1)
	acc.fill_changed.connect(func(_val): counts["changed"] += 1)

	assert_true(acc.is_empty(), "Accumulator must start empty")
	assert_false(acc.is_filled(), "Accumulator must not start filled")
	assert_almost_eq(acc.get_fill(), 0.0, 0.0001)

	for _i in range(40):
		acc.process_error_delta(0.0, 0.02)
	assert_true(acc.is_filled(), "Accumulator must reach filled state on repeated zero error")
	assert_eq(counts["started"], 1, "fill_started should fire once on charge")
	assert_eq(counts["filled"], 1, "filled should fire once upon reaching 1.0")
	assert_gt(counts["changed"], 0)

	for _i in range(40):
		acc.process_error_delta(200.0, 0.02)
	assert_true(acc.is_empty(), "Accumulator must drain back to empty when off-target")
	assert_eq(counts["emptied"], 1, "emptied should fire once upon draining to 0.0")

	acc.set_fill(0.4)
	assert_almost_eq(acc.get_fill(), 0.4, 0.0001)
	acc.reset()
	assert_true(acc.is_empty(), "reset() must return accumulator to empty")
	acc.free()
