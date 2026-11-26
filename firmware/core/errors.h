/*
 * ECUStim - error codes.
 *
 * Numbers follow the SCPI-99 standard error list so that existing
 * instrument tooling (and humans used to bench gear) recognise them.
 */
#pragma once

enum {
    ECU_OK                     = 0,
    ECU_ERR_SYNTAX             = -102,
    ECU_ERR_DATA_TYPE          = -104,
    ECU_ERR_PARAM_NOT_ALLOWED  = -108,
    ECU_ERR_MISSING_PARAM      = -109,
    ECU_ERR_UNDEF_HEADER       = -113,
    ECU_ERR_SUFFIX_RANGE       = -114,
    ECU_ERR_EXEC               = -200,
    ECU_ERR_SETTINGS_CONFLICT  = -221,
    ECU_ERR_OUT_OF_RANGE       = -222,
    ECU_ERR_HW_MISSING         = -241,
    ECU_ERR_INPUT_OVERRUN      = -363,
};

const char *ecu_err_str(int code);
