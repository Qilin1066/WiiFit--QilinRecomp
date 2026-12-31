# Extend the pinned SDL Wii driver with the IR camera. SDL owns Bluetooth HID,
# extension handshakes, MotionPlus, buttons and rumble. Four touchpad fingers
# carry the camera's dots to the host layer, without opening the HID device twice.
#
# SDL's own file stays as it is: a source given with FETCHCONTENT_SOURCE_DIR_SDL3 may
# be another project's too. The build takes a copy with the changes, in its own folder
# (cmake/wii-balance-board.cmake adds its own, then writes it).
set(wii_driver "${sdl3_SOURCE_DIR}/src/joystick/hidapi/SDL_hidapi_wii.c")
set(wii_copy "${CMAKE_CURRENT_BINARY_DIR}/wii-remote/SDL_hidapi_wii.c")
# (A source given from elsewhere may change: the copy is made again then.)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${wii_driver}")
file(READ "${wii_driver}" wii_source)
if(wii_source MATCHES "Qilin Wii")
    # A build from before the copy changed SDL's file in place, maybe with earlier changes than these: the pinned
    # one is taken from its repository.
    find_package(Git QUIET)
    set(wii_got 1)
    if(GIT_EXECUTABLE)
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${sdl3_SOURCE_DIR}" show HEAD:src/joystick/hidapi/SDL_hidapi_wii.c
                        RESULT_VARIABLE wii_got OUTPUT_FILE "${CMAKE_CURRENT_BINARY_DIR}/SDL_hidapi_wii.pinned.c" ERROR_QUIET)
    endif()
    if(NOT wii_got EQUAL 0)
        message(FATAL_ERROR "SDL's Wii driver holds an earlier version of this project's patches: "
                            "delete ${sdl3_SOURCE_DIR} (or the build folder) and configure again")
    endif()
    file(READ "${CMAKE_CURRENT_BINARY_DIR}/SDL_hidapi_wii.pinned.c" wii_source)
endif()

function(wii_replace before after)
    string(FIND "${wii_source}" "${before}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "SDL Wii driver changed: review the IR camera patch")
    endif()
    string(REPLACE "${before}" "${after}" wii_source "${wii_source}")
    set(wii_source "${wii_source}" PARENT_SCOPE)
endfunction()

wii_replace("#include \"SDL_hidapi_nintendo.h\"" [=[
#include "SDL_hidapi_nintendo.h"
#include "qilin/host/wii_ir.h" // Qilin Wii IR support
]=])

wii_replace("return k_eWiiInputReportIDs_ButtonData5;" "return k_eWiiInputReportIDs_ButtonData7;")

wii_replace("    // Initialize player index (needed for setting LEDs)" [=[
    // Qilin: enable the IR camera in basic mode alongside accel and extension data.
    if (ctx->m_eExtensionControllerType == k_eWiiExtensionControllerType_None ||
        ctx->m_eExtensionControllerType == k_eWiiExtensionControllerType_Nunchuk) {
        const Uint8 on[] = { 0x13, 0x04 };
        const Uint8 on2[] = { 0x1a, 0x04 };
        const Uint8 enable[] = { 0x08 };
        const Uint8 sensitivity1[] = { 0x02, 0x00, 0x00, 0x71, 0x01, 0x00, 0xaa, 0x00, 0x64 };
        const Uint8 sensitivity2[] = { 0x63, 0x03 };
        const Uint8 basic[] = { 0x01 };
        SDL_PrivateJoystickAddTouchpad(joystick, 4);
        const bool camera_enabled = WriteOutput(ctx, on, sizeof(on), true) &&
                                    WriteOutput(ctx, on2, sizeof(on2), true);
        SDL_Delay(50); // allow the camera to start before its registers are written
        if (!camera_enabled || !WriteRegister(ctx, 0xb00030, enable, sizeof(enable), true) ||
            !WriteRegister(ctx, 0xb00000, sensitivity1, sizeof(sensitivity1), true) ||
            !WriteRegister(ctx, 0xb0001a, sensitivity2, sizeof(sensitivity2), true) ||
            !WriteRegister(ctx, 0xb00033, basic, sizeof(basic), true) ||
            !WriteRegister(ctx, 0xb00030, enable, sizeof(enable), true)) {
            SDL_Log("Wii Remote IR camera setup failed: %s", SDL_GetError());
        }
    }

    // Initialize player index (needed for setting LEDs)
]=])

wii_replace("    // IR camera data is not supported" [=[
    if (ctx->m_rgucReadBuffer[0] == k_eWiiInputReportIDs_ButtonData7) {
        QilinWiiIrDot dots[4];
        unsigned i;
        qilin_wii_ir_decode(ctx->m_rgucReadBuffer + 6, dots);
        for (i = 0; i < 4; ++i) {
            SDL_SendJoystickTouchpad(ctx->timestamp, joystick, 0, i, dots[i].visible,
                                    dots[i].x / 1023.0f, dots[i].y / 767.0f,
                                    dots[i].visible ? 1.0f : 0.0f);
        }
    }
]=])

wii_replace([=[        GetExtensionData(&data, ctx->m_rgucReadBuffer + 16, 6);]=] [=[
        GetAccelerometer(&data, ctx->m_rgucReadBuffer + 3);
        GetExtensionData(&data, ctx->m_rgucReadBuffer + 16, 6);
]=])
