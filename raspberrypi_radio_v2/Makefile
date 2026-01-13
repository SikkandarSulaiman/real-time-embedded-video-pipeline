# Raspberry Pi Radio v2 - Makefile

CC = gcc
CFLAGS = -Wall -Wextra -O2 -pthread \
         -I. \
         -I./utils \
         -I./channels \
         -I./coordinators \
         -I./coordinators/control_flow \
         -I./coordinators/image_flow \
         -I./transport \
         -I../common/message
LDFLAGS = -pthread -lm -lwiringPi

# Build directory
BUILD_DIR = build
OBJ_DIR = $(BUILD_DIR)/obj

# Source files
SOURCES = main.c \
          utils/log.c \
          utils/msg_queue.c \
          utils/threading.c \
          utils/queue.c \
          utils/task_queues.c \
          utils/message_router.c \
          utils/shared_buffers.c \
          transport/spi_driver.c \
          channels/spi_channel.c \
          channels/tcp_channel.c \
          coordinators/image_flow/image_flow_coordinator.c \
          coordinators/control_flow/control_flow_coordinator.c \
		  coordinators/control_flow/external_message_handler.c \
		  coordinators/control_flow/gpio_handler.c \
          ../common/message/message.c

# Object files (in build directory)
OBJECTS = $(addprefix $(OBJ_DIR)/, $(SOURCES:.c=.o))

# Target executable
TARGET = raspberrypi_radio_v2
ARMHF_CC = arm-linux-gnueabihf-gcc
ARMHF_TARGET = raspberrypi_radio_v2_armhf

# Default target
all: $(BUILD_DIR) $(OBJ_DIR) $(TARGET)

# Create build directories
$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

$(OBJ_DIR):
	@mkdir -p $(OBJ_DIR)
	@mkdir -p $(OBJ_DIR)/utils
	@mkdir -p $(OBJ_DIR)/channels
	@mkdir -p $(OBJ_DIR)/coordinators/control_flow
	@mkdir -p $(OBJ_DIR)/coordinators/image_flow
	@mkdir -p $(OBJ_DIR)/transport
	@mkdir -p $(OBJ_DIR)/../common/message

# Build 32-bit (armhf) binary
armhf:
	@echo "Cleaning and building 32-bit (armhf) binary..."
	$(MAKE) clean
	$(MAKE) CC=$(ARMHF_CC) TARGET=$(ARMHF_TARGET) all

# Link
$(TARGET): $(OBJECTS)
	@echo "Linking $@..."
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS)
	@echo "Build complete!"

# Compile
$(OBJ_DIR)/%.o: %.c
	@echo "Compiling $<..."
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# Clean
clean:
	@echo "Cleaning..."
	rm -rf $(BUILD_DIR) $(TARGET)
	@echo "Clean complete!"

# Install (optional - for deployment to Pi)
install: $(TARGET)
	@echo "Installing to /usr/local/bin..."
	sudo cp $(TARGET) /usr/local/bin/
	sudo chmod +x /usr/local/bin/$(TARGET)
	@echo "Installation complete!"

# Run
run: $(TARGET)
	sudo ./$(TARGET) -v

# Debug run
debug: $(TARGET)
	sudo ./$(TARGET) -d

# Help
help:
	@echo "Raspberry Pi Radio v2 - Build System"
	@echo ""
	@echo "Targets:"
	@echo "  all      - Build the application (default)"
	@echo "  armhf    - Clean and build 32-bit (armhf) binary"
	@echo "  clean    - Remove build artifacts"
	@echo "  install  - Install to /usr/local/bin"
	@echo "  run      - Build and run with verbose logging"
	@echo "  debug    - Build and run with debug logging"
	@echo "  help     - Show this help message"
	@echo ""
	@echo "Usage:"
	@echo "  make            # Build"
	@echo "  make clean      # Clean"
	@echo "  make run        # Build and run"

.PHONY: all clean install run debug help
