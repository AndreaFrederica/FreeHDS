#ifndef FREEHDS_MATH_SCPI_H
#define FREEHDS_MATH_SCPI_H
#include "scpi.h"

enum math_request {
    MQ_CAP, MQ_STATE, MQ_OPS, MQ_EXPR, MQ_VIEW, MQ_DISPLAY, MQ_PARAM, MQ_PAGE, MQ_MARK,
    MQ_MEAS, MQ_POWER, MQ_EVENTS, MQ_ALIGN, MQ_AUTO, MQ_RESET, MQ_RAW,
    MQ_SETUP, MQ_RANGE, MQ_REF, MQ_PEAKS, MQ_HARMONICS, MQ_SPECTRUM, MQ_SAVE, MQ_SLOTS, MQ_PINS
};

int math_set(const scpi_req_t *req);
int math_query(const scpi_req_t *req, scpi_out_t *out);

// Part of the existing app command table. Do not consume a loader or link table.
#define MATH_COMMANDS \
    {":MATH:CAPabilities", NULL, math_query, (void *)MQ_CAP}, \
    {":MATH:STATe", NULL, math_query, (void *)MQ_STATE}, \
    {":MATH:OPERations", NULL, math_query, (void *)MQ_OPS}, \
    {":MATH#:EXPRession", math_set, math_query, (void *)MQ_EXPR}, \
    {":MATH#:VIEW", math_set, math_query, (void *)MQ_VIEW}, \
    {":MATH:DISPlay", math_set, math_query, (void *)MQ_DISPLAY}, \
    {":MATH:PARameters", math_set, math_query, (void *)MQ_PARAM}, \
    {":MATH:PAGE", math_set, NULL, (void *)MQ_PAGE}, \
    {":MATH:PINs", math_set, math_query, (void *)MQ_PINS}, \
    {":MATH:MARKers", math_set, math_query, (void *)MQ_MARK}, \
    {":MATH#:MEASure", NULL, math_query, (void *)MQ_MEAS}, \
    {":MATH:POWer", NULL, math_query, (void *)MQ_POWER}, \
    {":MATH#:EVENts", NULL, math_query, (void *)MQ_EVENTS}, \
    {":MATH#:ALIGn", math_set, math_query, (void *)MQ_ALIGN}, \
    {":MATH#:AUTO", math_set, NULL, (void *)MQ_AUTO}, \
    {":MATH:RESet", math_set, NULL, (void *)MQ_RESET}, \
    {":MATH#:SAVE", math_set, NULL, (void *)MQ_SAVE}, \
    {":MATH:REFerences", NULL, math_query, (void *)MQ_SLOTS}, \
    {":MATH:RAW", NULL, math_query, (void *)MQ_RAW}, \
    {":MATH:FFT:SETup", math_set, math_query, (void *)MQ_SETUP}, \
    {":MATH:FFT:RANGe", math_set, math_query, (void *)MQ_RANGE}, \
    {":MATH:FFT:REFerence", math_set, math_query, (void *)MQ_REF}, \
    {":MATH:FFT:PEAKs", NULL, math_query, (void *)MQ_PEAKS}, \
    {":MATH:FFT:HARMonics", NULL, math_query, (void *)MQ_HARMONICS}, \
    {":MATH:FFT:MEASure", NULL, math_query, (void *)MQ_SPECTRUM},
#endif
