from app.metrics import MetricsCollector


def test_record_requested_then_assigned_tracks_wait_time():
    metrics = MetricsCollector()
    metrics.record_requested(10, now=100.0)

    metrics.record_tick_events(
        {"assignments": [{"vehicle_id": 1, "request_id": 10, "eta_s": 42.0}]}, now=104.0
    )

    snapshot = metrics.snapshot()
    assert snapshot["assignment_count"] == 1
    assert snapshot["wait_time_s"] == {"count": 1, "avg": 4.0, "min": 4.0, "max": 4.0}
    assert snapshot["eta_s"] == {"count": 1, "avg": 42.0, "min": 42.0, "max": 42.0}
    assert snapshot["pending_requests"] == 0


def test_assignment_without_a_matching_request_still_counts_but_skips_wait_time():
    metrics = MetricsCollector()

    metrics.record_tick_events(
        {"assignments": [{"vehicle_id": 1, "request_id": 999, "eta_s": 10.0}]}
    )

    snapshot = metrics.snapshot()
    assert snapshot["assignment_count"] == 1
    assert snapshot["wait_time_s"]["count"] == 0
    assert snapshot["eta_s"]["count"] == 1


def test_pending_requests_counts_unassigned_requests():
    metrics = MetricsCollector()
    metrics.record_requested(1)
    metrics.record_requested(2)

    metrics.record_tick_events({"assignments": [{"vehicle_id": 1, "request_id": 1, "eta_s": 5.0}]})

    assert metrics.snapshot()["pending_requests"] == 1


def test_empty_snapshot_reports_zero_counts_and_none_stats():
    metrics = MetricsCollector()

    snapshot = metrics.snapshot()

    assert snapshot == {
        "assignment_count": 0,
        "pending_requests": 0,
        "wait_time_s": {"count": 0, "avg": None, "min": None, "max": None},
        "eta_s": {"count": 0, "avg": None, "min": None, "max": None},
    }


def test_no_assignments_in_tick_result_leaves_metrics_unchanged():
    metrics = MetricsCollector()
    metrics.record_requested(1)

    metrics.record_tick_events({"assignments": []})

    snapshot = metrics.snapshot()
    assert snapshot["assignment_count"] == 0
    assert snapshot["pending_requests"] == 1


def test_max_samples_caps_the_rolling_window():
    metrics = MetricsCollector(max_samples=3)

    for i in range(5):
        metrics.record_requested(i, now=0.0)
        metrics.record_tick_events(
            {"assignments": [{"vehicle_id": 1, "request_id": i, "eta_s": float(i)}]}, now=0.0
        )

    assert metrics.snapshot()["eta_s"]["count"] == 3
