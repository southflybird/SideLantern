/**
 * @file src/office_wire.h
 * @brief Versioned Windows office-mode extension shared by the host and player.
 */
#pragma once

#define SL_OFFICE_ATTRIBUTE "x-sidelantern-office"  ///< SDP opt-in name.
#define SL_OFFICE_FEC_ATTRIBUTE "x-sidelantern-office-fec"  ///< Opt into one parity packet for small healthy-link updates.
#define SL_OFFICE_SDR_ATTRIBUTE "x-sidelantern-office-sdr"  ///< Full-range Rec. 709 HEVC, independent of HDR.
#define SL_OFFICE_SDR_OFFER "a=" SL_OFFICE_SDR_ATTRIBUTE ":1"  ///< Exact SDP capability line advertised by a compatible host.
#define SL_CHROMA_ATTRIBUTE "x-sidelantern-static-chroma"  ///< Optional per-tile chroma on Main10 SDR.
#define SL_CHROMA_OFFER "a=" SL_CHROMA_ATTRIBUTE ":1"  ///< Both ends must opt in.
#define SL_OFFICE_VERSION "1"  ///< Client supports cursor-free video and native system shapes.
#define SL_OFFICE_PACKET 0x5510  ///< Reliable control message carrying a single shape byte.

/** @brief Shape indices on the wire. No pointer coordinates are echoed to the player. */
enum sl_cursor_shape {
  SL_VIDEO_CURSOR,  ///< Use the host pointer already embedded in video.
  SL_HIDDEN,  ///< Host application has hidden the pointer.
  SL_ARROW,  ///< Default or unrecognized application pointer.
  SL_TEXT,  ///< Text selection.
  SL_WAIT,  ///< Busy.
  SL_CROSS,  ///< Precision selection.
  SL_PROGRESS,  ///< Working in background.
  SL_NWSE,  ///< Resize along the northwest diagonal.
  SL_NESW,  ///< Resize along the northeast diagonal.
  SL_EW,  ///< Horizontal resize.
  SL_NS,  ///< Vertical resize.
  SL_MOVE,  ///< Move in any direction.
  SL_NO,  ///< Operation forbidden.
  SL_HAND,  ///< Link.
  SL_SHAPE_COUNT  ///< Exclusive upper bound.
};
