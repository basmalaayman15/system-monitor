
#include "anomaly.h"

#include <math.h>
#include <stdio.h>

static int checks = 0;
static int failures = 0;

#define CHECK(condition) do { \
    checks++; \
    if (!(condition)) { \
        failures++; \
        printf("FAIL: %s (line %d)\n", #condition, __LINE__); \
    } \
} while (0)

static void test_initialization(void)
{
    anomaly_detector_t detector;

    anomaly_init(&detector);

    CHECK(detector.count == 0);
    CHECK(detector.next == 0);
}

static void test_minimum_samples(void)
{
    anomaly_detector_t detector;
    anomaly_result_t result;

    anomaly_init(&detector);

    for (int i = 0; i < 9; i++) {
        CHECK(anomaly_update(&detector, 20.0, &result) == 0);
        CHECK(result.ready == 0);
    }

    CHECK(anomaly_update(&detector, 20.0, &result) == 0);
    CHECK(result.ready == 0);

    CHECK(anomaly_update(&detector, 20.0, &result) == 0);
    CHECK(result.ready == 1);
    CHECK(result.is_anomaly == 0);
}

static void test_anomaly_detection(void)
{
    anomaly_detector_t detector;
    anomaly_result_t result;

    anomaly_init(&detector);

    for (int i = 0; i < 10; i++)
        anomaly_update(&detector, 20.0, &result);

    CHECK(anomaly_update(&detector, 95.0, &result) == 0);
    CHECK(result.ready == 1);
    CHECK(result.zero_variance == 1);
    CHECK(result.is_anomaly == 1);
}

static void test_normal_value(void)
{
    anomaly_detector_t detector;
    anomaly_result_t result;

    anomaly_init(&detector);

    for (int i = 0; i < 10; i++)
        anomaly_update(&detector, 20.0, &result);

    CHECK(anomaly_update(&detector, 20.0, &result) == 0);
    CHECK(result.is_anomaly == 0);
}

static void test_rolling_window(void)
{
    anomaly_detector_t detector;
    anomaly_result_t result;

    anomaly_init(&detector);

    for (int i = 0; i < 35; i++)
        CHECK(anomaly_update(&detector, 10.0, &result) == 0);

    CHECK(detector.count == ANOMALY_WINDOW);
    CHECK(detector.next == 5);
}

static void test_invalid_input(void)
{
    anomaly_detector_t detector;
    anomaly_result_t result;

    anomaly_init(&detector);

    CHECK(anomaly_update(&detector, NAN, &result) == -1);
    CHECK(detector.count == 0);
}

int main(void)
{
    test_initialization();
    test_minimum_samples();
    test_anomaly_detection();
    test_normal_value();
    test_rolling_window();
    test_invalid_input();

    printf("\nAnomaly tests: %d checks, %d failed\n",
           checks, failures);

    return failures == 0 ? 0 : 1;
}
