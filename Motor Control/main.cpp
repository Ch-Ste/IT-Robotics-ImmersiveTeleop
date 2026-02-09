#if defined(_WIN32) || defined(_WIN64)
  #include <conio.h>
  #include <windows.h>
#endif

#include <stdlib.h>
#include <stdio.h>
#include <iostream>

// Include the Dynamixel SDK header
#include "dynamixel_sdk.h" 

// --- AX-12A Control Table Addresses ---
#define ADDR_MX_TORQUE_ENABLE       24
#define ADDR_MX_GOAL_POSITION       30
#define ADDR_MX_PRESENT_POSITION    36

// --- Protocol Version ---
#define PROTOCOL_VERSION            1.0      // AX-12A uses Protocol 1.0

// --- Default Settings ---
#define DXL_ID                      1        // Check the app
#define BAUDRATE                    1000000  // Check this in the app
#define DEVICENAME                  "COM8"   

#define TORQUE_ENABLE               1
#define TORQUE_DISABLE              0

int main() {
    // 1. Initialize PortHandler & PacketHandler
    dynamixel::PortHandler *portHandler = dynamixel::PortHandler::getPortHandler(DEVICENAME);
    dynamixel::PacketHandler *packetHandler = dynamixel::PacketHandler::getPacketHandler(PROTOCOL_VERSION);

    int dxl_comm_result = COMM_TX_FAIL;
    uint8_t dxl_error = 0;

    // 2. Open Port
    if (portHandler->openPort()) {
        printf("Succeeded to open the port!\n");
    } else {
        printf("Failed to open the port!\n");
        return 0;
    }

    // 3. Set Baud Rate
    if (portHandler->setBaudRate(BAUDRATE)) {
        printf("Succeeded to change the baudrate!\n");
    } else {
        printf("Failed to change the baudrate!\n");
        return 0;
    }

    // 4. Enable Torque (Wake up the motor)
    dxl_comm_result = packetHandler->write1ByteTxRx(portHandler, DXL_ID, ADDR_MX_TORQUE_ENABLE, TORQUE_ENABLE, &dxl_error);
    if (dxl_comm_result != COMM_SUCCESS) {
        printf("%s\n", packetHandler->getTxRxResult(dxl_comm_result));
    } else if (dxl_error != 0) {
        printf("%s\n", packetHandler->getRxPacketError(dxl_error));
    } else {
        printf("Torque Enabled \n");
    }

    // 5. Move to Position 512 (Center)
    int goal_position = 90; 
    printf("Moving to position: %d\n", goal_position);
    
    dxl_comm_result = packetHandler->write2ByteTxRx(portHandler, DXL_ID, ADDR_MX_GOAL_POSITION, goal_position, &dxl_error);
    
    if (dxl_comm_result != COMM_SUCCESS) {
        printf("%s\n", packetHandler->getTxRxResult(dxl_comm_result));
    } else {
        printf("Successfully sent move command.\n");
    }

    // 6. Close Port
    portHandler->closePort();

    return 0;
}