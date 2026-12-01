#pragma once

// Sv39 satp[59:44]. Hardware may implement fewer low ASID bits.
#define SATP_ASID_SHIFT 44
#define SATP_ASID_BITS 16
#define SATP_ASID_MASK (0xffffULL << SATP_ASID_SHIFT)
