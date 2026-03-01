#
# Copyright (c) 2022 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(WiFi_BLE_Camera)

if(CONFIG_APP_SIMPLE_MAIN_PIPELINE)
	target_sources(app PRIVATE
		src/main.c
		transport/wifi_manager.c
	)
else()
	FILE(GLOB app_sources src/*.c)
	target_sources(app PRIVATE ${app_sources})
	FILE(GLOB channel_sources channels/*.c)
	target_sources(app PRIVATE ${channel_sources})
	FILE(GLOB coordinator_image_sources coordinators/image_flow/*.c)
	FILE(GLOB coordinator_control_sources coordinators/control_flow/*.c)
	target_sources(app PRIVATE ${coordinator_image_sources} ${coordinator_control_sources})
	FILE(GLOB transport_sources transport/*.c)
	target_sources(app PRIVATE ${transport_sources})
	target_sources(app PRIVATE ../common/message/message.c)
endif()

target_include_directories(app PRIVATE include)
target_include_directories(app PRIVATE transport)
target_include_directories(app PRIVATE channels)
target_include_directories(app PRIVATE coordinators)
target_include_directories(app PRIVATE coordinators/image_flow)
target_include_directories(app PRIVATE coordinators/control_flow)
target_include_directories(app PRIVATE ../common/message)
