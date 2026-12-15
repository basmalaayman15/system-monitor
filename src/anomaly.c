
#include "anomaly.h"

#include <math.h>
#include <stddef.h>

void anomaly_init(anomaly_detector_t *detector)
{
    if (detector == NULL)
        return;

    detector->count = 0;
    detector->next = 0;
}

int anomaly_update(
    anomaly_detector_t *detector,
    double value,
    anomaly_result_t *result
)
{
    if (detector == NULL || result == NULL || !isfinite(value))
        return -1;

    result->ready = 0;
    result->is_anomaly = 0;
    result->zero_variance = 0;
    result->mean = 0.0;
    result->stddev = 0.0;
    result->z_score = 0.0;

    if (detector->count >= ANOMALY_MIN_SAMPLES) {
        double sum = 0.0;

        for (int i = 0; i < detector->count; i++)
            sum += detector->values[i];

        double mean = sum / detector->count;
        double squared_sum = 0.0;

        for (int i = 0; i < detector->count; i++) {
            double difference = detector->values[i] - mean;
            squared_sum += difference * difference;
        }

        double variance = squared_sum / detector->count;
        double stddev = sqrt(variance);
        double difference = value - mean;

        result->ready = 1;
        result->mean = mean;
        result->stddev = stddev;

        if (stddev < 1e-9) {
            result->zero_variance = 1;
            result->is_anomaly = fabs(difference) > 1e-9;
        } else {
            result->z_score = difference / stddev;
            result->is_anomaly = fabs(result->z_score) > 3.0;
        }
    }

    detector->values[detector->next] = value;

    detector->next =
        (detector->next + 1) % ANOMALY_WINDOW;

    if (detector->count < ANOMALY_WINDOW)
        detector->count++;

    return 0;
}
