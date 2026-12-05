# ESP32-C6 co-processor firmware for the Guition hub: ESP-Hosted Wi-Fi + BLE (as ESPHome's stock image)
# plus the OpenThread RCP feature, with spinel carried over the SDIO link to the P4.
cmake_minimum_required(VERSION 3.5)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(guition_c6_thread_rcp)
