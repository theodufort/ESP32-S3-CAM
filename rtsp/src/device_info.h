/**
 * @file device_info.h
 * @brief Device info printout (chip, memory, network, RTSP server)
 */

#pragma once
#include "rtsp_stream.h"
#include "camera_manager.h"
#include "network_quality.h"

/**
 * @brief Print the full device info to serial
 * @param rtsp RTSP streaming manager
 * @param cam Camera manager
 * @param netQ Network quality monitor
 */
void printDeviceInfo(RTSPStream& rtsp, CameraManager& cam,
                     NetworkQuality& netQ);
