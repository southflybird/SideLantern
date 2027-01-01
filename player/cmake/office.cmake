# Add Windows-only hooks to build-tree copies of the pinned Moonlight sources.
# Keep the submodule and its public ABI intact. Fail loudly on incompatible updates.
function(office_hook name anchor hook)
    set(original "${MOONLIGHT_COMMON_C_DIR}/src/${name}.c")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${original}")
    file(READ "${original}" contents)
    string(FIND "${contents}" "${anchor}" offset)
    if(offset EQUAL -1)
        message(FATAL_ERROR "Moonlight ${name} changed. Review the SideLantern office extension.")
    endif()
    string(REPLACE "${anchor}" "${hook}\n${anchor}" patched "${contents}")
    set(generated "${CMAKE_CURRENT_BINARY_DIR}/office/${name}.c")
    file(CONFIGURE OUTPUT "${generated}" CONTENT "#include \"office_bridge.h\"\n@patched@" @ONLY)
    get_target_property(sources moonlight-common-c SOURCES)
    list(FILTER sources EXCLUDE REGEX "(^|/)${name}[.]c$")
    set_property(TARGET moonlight-common-c PROPERTY SOURCES "${sources}" "${generated}")
endfunction()

target_include_directories(moonlight-common-c PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${MOONLIGHT_COMMON_C_DIR}/src")
target_sources(moonlight-common-c PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/office_bridge.c")

office_hook(RtspConnection [=[        // Look for the SDP attribute that indicates we're dealing with a server that supports RFI]=] [=[
        if (IS_SUNSHINE() && sl_office_requested()) {
            sl_office_select_sdr(response.payload, serverInfo->serverCodecModeSupport, &StreamConfig, &NegotiatedVideoFormat);
        }]=])
office_hook(SdpGenerator [=[    err |= addAttributeString(&optionHead, "x-nv-video[0].maxFPS", payloadStr);]=] [=[
    if (IS_SUNSHINE() && sl_office_requested()) {
        err |= addAttributeString(&optionHead, SL_OFFICE_ATTRIBUTE, SL_OFFICE_VERSION);
        err |= addAttributeString(&optionHead, SL_OFFICE_FEC_ATTRIBUTE, "1");
        if (StreamConfig.colorRange == COLOR_RANGE_FULL && StreamConfig.colorSpace == COLORSPACE_REC_709 &&
            (NegotiatedVideoFormat == VIDEO_FORMAT_H265 || NegotiatedVideoFormat == VIDEO_FORMAT_H265_MAIN10)) {
            err |= addAttributeString(&optionHead, SL_OFFICE_SDR_ATTRIBUTE, "1");
            if (NegotiatedVideoFormat == VIDEO_FORMAT_H265_MAIN10 && sl_chroma_requested()) {
                err |= addAttributeString(&optionHead, SL_CHROMA_ATTRIBUTE, "1");
            }
        }
    }]=])
office_hook(ControlStream [=[            // Process HDR data immediately]=] [=[
            if (encryptedControlStream && ctlHdr->type == SL_OFFICE_PACKET) {
                sl_office_receive((const unsigned char*)(ctlHdr + 1), packetLength - (int)sizeof(*ctlHdr));
                free(ctlHdr);
                continue;
            }]=])
