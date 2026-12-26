extends "res://addons/gut/test.gd"

func test_fill_accumulator_charges_emits_signals_and_drains():
	var acc = FillAccumulator.new()
	assert_almost_eq(acc.fill_rate, 1.6, 0.0001)
	assert_almost_eq(acc.drain_rate, 2.0, 0.0001)
	assert_almost_eq(acc.fill_acceleration, 32.0, 0.0001)
	assert_almost_eq(acc.drain_acceleration, 32.0, 0.0001)
	assert_almost_eq(acc.error_doubling_distance, 100.0, 0.0001)
	assert_false(acc.has_method("set_fill_sec"), "set_fill_sec must be removed")
	assert_false(acc.has_method("get_fill_sec"), "get_fill_sec must be removed")
	assert_false(acc.has_method("set_drain_sec"), "set_drain_sec must be removed")
	assert_false(acc.has_method("get_drain_sec"), "get_drain_sec must be removed")

	acc.process_callback = FillAccumulator.PROCESS_MANUAL
	acc.fill_rate = 2.0
	acc.drain_rate = 4.0
	acc.fill_acceleration = 64.0
	acc.drain_acceleration = 64.0
	acc.error_doubling_distance = 100.0

	var counts = {"started": 0, "filled": 0, "emptied": 0, "changed": 0}
	var last_fill = {"value": -1.0}
	acc.fill_started.connect(func(): counts["started"] += 1)
	acc.filled.connect(func(): counts["filled"] += 1)
	acc.emptied.connect(func(): counts["emptied"] += 1)
	acc.fill_changed.connect(func(val):
		counts["changed"] += 1
		last_fill["value"] = val
	)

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

	var changed_before_reset = counts["changed"]
	var emptied_before_reset = counts["emptied"]
	acc.set_fill(0.4)
	assert_almost_eq(acc.get_fill(), 0.4, 0.0001)
	acc.reset()
	assert_true(acc.is_empty(), "reset() must return accumulator to empty")
	assert_eq(counts["changed"], changed_before_reset + 1, "reset() must emit fill_changed(0.0) when fill > 0")
	assert_almost_eq(last_fill["value"], 0.0, 0.0001, "reset() must emit fill_changed with 0.0")
	assert_eq(counts["emptied"], emptied_before_reset + 1, "reset() must emit emptied when transitioning from non-empty")

	acc.reset()
	assert_eq(counts["changed"], changed_before_reset + 1, "reset() on already-empty accumulator must not emit fill_changed")
	assert_eq(counts["emptied"], emptied_before_reset + 1, "reset() on already-empty accumulator must not emit emptied")
	acc.free()
