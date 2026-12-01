ASSERT(__flash_binary_end <= 0x10200000, "RP demo firmware overlaps the FS partition")
ASSERT(!DEFINED(rp_demo_ab_slot) || __flash_binary_end <= 0x100FF000, "RP HDMI showcase exceeds the A/B slot")
