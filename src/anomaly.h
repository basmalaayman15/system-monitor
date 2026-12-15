
#ifndef ANOMALY_H
#define ANOMALY_H

#define ANOMALY_WINDOW 30
#define ANOMALY_MIN_SAMPLES 10

typedef struct {
    double values[ANOMALY_WINDOW];
    int count;
    int next;
} anomaly_detector_t;

typedef struct {
    int ready;
    int is_anomaly;
    int zero_variance;
    double mean;
    double stddev;
    double z_score;
} anomaly_result_t;

void anomaly_init(anomaly_detector_t *detector);

int anomaly_update(
    anomaly_detector_t *detector,
    double value,
    anomaly_result_t *result
);

#endif
