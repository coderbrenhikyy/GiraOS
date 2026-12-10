#pragma once
// GiraOS Elite v4.7 — Mapa de registradores MMIO e descritores EDMA do Qualcomm Atheros QCA9565 (AR9565).
// 100% autoral e freestanding (-ffreestanding -nostdlib -Wall -Wextra -Werror).
//
// Alvo fisico: Dell Inspiron 15 5558 — Qualcomm Atheros QCA9565 / WB335 (PCI 168C:0036,
// subsys 1028:020E, rev 01), 1x1 2,4 GHz 802.11b/g/n + coexistencia Bluetooth MCI (AR3012).
// Arquitetura de hardware: familia Osprey/AR9300 (EDMA RX FIFO + QCU/DCU TX + RF 65nm/40nm).

#include "../../include/types.hpp"

namespace qca9565 {

// ------------------------------------------------------------------ PCI IDs e SREV
inline constexpr uint16_t PCI_VID_QUALCOMM   = 0x168Cu;
inline constexpr uint16_t PCI_DID_QCA9565    = 0x0036u;
inline constexpr uint16_t PCI_DID_QCA9485    = 0x0032u;
inline constexpr uint16_t PCI_DID_QCA9462    = 0x0034u;
inline constexpr uint16_t SUBSYS_DELL_VID    = 0x1028u;
inline constexpr uint16_t SUBSYS_DELL_5558   = 0x020Eu;

inline constexpr uint32_t SREV_VERSION_AR9565 = 0x02C0u; // AR9565 (Aphrodite / WB335)
inline constexpr uint32_t SREV_VERSION_AR9485 = 0x0240u;
inline constexpr uint32_t SREV_VERSION_AR9462 = 0x0280u;
inline constexpr uint32_t SREV_VERSION_MASK   = 0x0003FC00u;
inline constexpr uint32_t SREV_VERSION_SHIFT  = 10u;
inline constexpr uint32_t SREV_REV_MASK       = 0x0000000Fu;

// ------------------------------------------------------------------ MAC / DMA core
inline constexpr uint32_t AR_CR                 = 0x0008u; // Command Register
inline constexpr uint32_t AR_CR_RXE             = 0x0000000Cu; // [v4.7 auditado: ath9k]
inline constexpr uint32_t AR_CR_RXD             = 0x00000020u;
inline constexpr uint32_t AR_CR_SWI             = 0x00000040u;

inline constexpr uint32_t AR_CFG                = 0x0014u; // Configuration & Status
inline constexpr uint32_t AR_CFG_SWTD           = 0x00000001u; // Byte swap TX desc
inline constexpr uint32_t AR_CFG_SWTB           = 0x00000002u; // Byte swap TX buf
inline constexpr uint32_t AR_CFG_SWRD           = 0x00000004u; // Byte swap RX desc
inline constexpr uint32_t AR_CFG_SWRB           = 0x00000008u; // Byte swap RX buf
inline constexpr uint32_t AR_CFG_SWRG           = 0x00000010u; // Byte swap regs
inline constexpr uint32_t AR_CFG_AP_ADHOC_INDIC = 0x00000020u;
inline constexpr uint32_t AR_CFG_CLK_GATE_DIS   = 0x00000400u;

inline constexpr uint32_t AR_MIRT               = 0x0020u; // Interrupt Rate Threshold
inline constexpr uint32_t AR_IER                = 0x0024u; // Interrupt Enable Register
inline constexpr uint32_t AR_IER_DISABLE        = 0x00000000u;
inline constexpr uint32_t AR_IER_ENABLE         = 0x00000001u;

inline constexpr uint32_t AR_TXCFG              = 0x0030u; // TX DMA Config
inline constexpr uint32_t AR_TXCFG_DMASZ_128B   = 0x00000006u;
inline constexpr uint32_t AR_TXCFG_FTRIG_512B   = 0x00000080u;

inline constexpr uint32_t AR_RXCFG              = 0x0034u; // RX DMA Config
inline constexpr uint32_t AR_RXCFG_DMASZ_128B   = 0x00000006u;
inline constexpr uint32_t AR_RXCFG_ZLFDMA       = 0x00000010u;

inline constexpr uint32_t AR_MIBC               = 0x0040u; // MIB Control
inline constexpr uint32_t AR_TOPS               = 0x0044u; // Timeout Prescale
inline constexpr uint32_t AR_RXNPTO             = 0x0048u; // No-Frame Received Timeout
inline constexpr uint32_t AR_TXNPTO             = 0x004Cu; // No-Frame Transmitted Timeout
inline constexpr uint32_t AR_RPGTO              = 0x0050u; // Receive Frame Gap Timeout
inline constexpr uint32_t AR_MACMISC            = 0x0058u; // MAC Misc Control

// EDMA RX FIFOs (AR9300/AR9565: 16 entradas HP, 128 entradas LP)
inline constexpr uint32_t AR_DATABUF_SIZE       = 0x0060u; // Tamanho maximo do buffer RX
inline constexpr uint32_t AR_RXFIFO_CFG         = 0x0064u;
inline constexpr uint32_t AR_HP_RXDP            = 0x0074u; // High-Priority RX FIFO push
inline constexpr uint32_t AR_LP_RXDP            = 0x0078u; // Low-Priority RX FIFO push
inline constexpr uint32_t AR_RXBP_THRESH        = 0x007Cu;

// ------------------------------------------------------------------ Interrupcoes (ISR/IMR)
inline constexpr uint32_t AR_ISR                = 0x0080u;
inline constexpr uint32_t AR_ISR_S0             = 0x0084u;
inline constexpr uint32_t AR_ISR_S1             = 0x0088u;
inline constexpr uint32_t AR_ISR_S2             = 0x008Cu;
inline constexpr uint32_t AR_ISR_S3             = 0x0090u;
inline constexpr uint32_t AR_ISR_S4             = 0x0094u;
inline constexpr uint32_t AR_ISR_S5             = 0x0098u;

inline constexpr uint32_t AR_IMR                = 0x00A0u;
inline constexpr uint32_t AR_IMR_S0             = 0x00A4u;
inline constexpr uint32_t AR_IMR_S1             = 0x00A8u;
inline constexpr uint32_t AR_IMR_S2             = 0x00ACu;
inline constexpr uint32_t AR_IMR_S3             = 0x00B0u;
inline constexpr uint32_t AR_IMR_S4             = 0x00B4u;
inline constexpr uint32_t AR_IMR_S5             = 0x00B8u;

inline constexpr uint32_t AR_ISR_RAC            = 0x00C0u; // Read-and-Clear ISR

inline constexpr uint32_t AR_ISR_RXOK           = 0x00000001u;
inline constexpr uint32_t AR_ISR_RXDESC         = 0x00000002u;
inline constexpr uint32_t AR_ISR_RXERR          = 0x00000004u;
inline constexpr uint32_t AR_ISR_RXNOPKT        = 0x00000008u;
inline constexpr uint32_t AR_ISR_RXEOL          = 0x00000010u;
inline constexpr uint32_t AR_ISR_RXORN          = 0x00000020u;
inline constexpr uint32_t AR_ISR_TXOK           = 0x00000040u;
inline constexpr uint32_t AR_ISR_TXDESC         = 0x00000080u;
inline constexpr uint32_t AR_ISR_TXERR          = 0x00000100u;
inline constexpr uint32_t AR_ISR_TXNOPKT        = 0x00000200u;
inline constexpr uint32_t AR_ISR_TXEOL          = 0x00000400u;
inline constexpr uint32_t AR_ISR_TXURN          = 0x00000800u;
inline constexpr uint32_t AR_ISR_MIB            = 0x00001000u;
inline constexpr uint32_t AR_ISR_SWI            = 0x00002000u;
inline constexpr uint32_t AR_ISR_RXPHY          = 0x00004000u;
inline constexpr uint32_t AR_ISR_RXKCM          = 0x00008000u;
inline constexpr uint32_t AR_ISR_SWBA           = 0x00010000u;
inline constexpr uint32_t AR_ISR_BMISS          = 0x00040000u;
inline constexpr uint32_t AR_ISR_BNR            = 0x00100000u;
inline constexpr uint32_t AR_ISR_RXCHIC         = 0x00200000u;
inline constexpr uint32_t AR_ISR_BCNMISC        = 0x00800000u;
inline constexpr uint32_t AR_ISR_TIM            = 0x00800000u;
inline constexpr uint32_t AR_ISR_QCBROVF        = 0x02000000u;
inline constexpr uint32_t AR_ISR_QCBRURN        = 0x04000000u;
inline constexpr uint32_t AR_ISR_QTRIG          = 0x08000000u;
inline constexpr uint32_t AR_ISR_GENTMR         = 0x10000000u;
inline constexpr uint32_t AR_ISR_HP_RXOK        = 0x00000001u;
inline constexpr uint32_t AR_ISR_LP_RXOK        = 0x00000002u;
inline constexpr uint32_t AR_ISR_MCI            = 0x40000000u;
inline constexpr uint32_t AR_ISR_FATAL          = 0x80000000u;

inline constexpr uint32_t AR_IMR_DEFAULT =
    AR_ISR_HP_RXOK | AR_ISR_LP_RXOK | AR_ISR_RXERR | AR_ISR_RXEOL | AR_ISR_RXORN |
    AR_ISR_TXOK | AR_ISR_TXERR | AR_ISR_TXURN;   // [v4.7] bits 30/31 sao TXINTM/RXINTM no ath9k, nao FATAL/MCI

// ------------------------------------------------------------------ QCU / DCU (TX DMA)
inline constexpr uint32_t AR_Q0_TXDP            = 0x0800u; // + 4*q (q = 0..9)
inline constexpr uint32_t AR_Q_TXE              = 0x0840u; // Queue TX Enable bitmask
inline constexpr uint32_t AR_Q_TXD              = 0x0880u; // Queue TX Disable bitmask
inline constexpr uint32_t AR_Q_TX_STATUS_START  = 0x0830u; // [v4.7 auditado: ath9k] // EDMA TX Status Ring Start
inline constexpr uint32_t AR_Q_TX_STATUS_END    = 0x0834u; // [v4.7 auditado: ath9k] // EDMA TX Status Ring End
inline constexpr uint32_t AR_Q0_CBRCFG          = 0x08C0u;
inline constexpr uint32_t AR_Q0_RDYTIMECFG      = 0x0900u;
inline constexpr uint32_t AR_Q0_MISC            = 0x09C0u;
inline constexpr uint32_t AR_Q0_STS             = 0x0A00u;

inline constexpr uint32_t AR_D0_QCUMASK         = 0x1000u; // + 4*d (d = 0..9)
inline constexpr uint32_t AR_D0_LCL_IFS         = 0x1040u; // CWmin / CWmax / AIFS
inline constexpr uint32_t AR_D0_RETRY_LIMIT     = 0x1080u; // Frame / Station retries
inline constexpr uint32_t AR_D0_CHNTIME         = 0x10C0u;
inline constexpr uint32_t AR_D0_MISC            = 0x1100u;
inline constexpr uint32_t AR_D_GBL_IFS_SIFS     = 0x1030u;
inline constexpr uint32_t AR_D_GBL_IFS_SLOT     = 0x1070u;
inline constexpr uint32_t AR_D_GBL_IFS_EIFS     = 0x10B0u;
inline constexpr uint32_t AR_D_GBL_IFS_MISC     = 0x10F0u;

inline constexpr uint32_t AR_Q_MISC_FSP_ASAP    = 0x00000000u;
inline constexpr uint32_t AR_Q_MISC_CBR_EXP_INC = 0x00000040u;
inline constexpr uint32_t AR_D_MISC_BKOFF_PERS  = 0x00000020u;

// ------------------------------------------------------------------ MCI / BT Coexistence
inline constexpr uint32_t AR_MCI_COMMAND0       = 0x1800u;
inline constexpr uint32_t AR_MCI_COMMAND1       = 0x1804u;
inline constexpr uint32_t AR_MCI_COMMAND2       = 0x1808u;
inline constexpr uint32_t AR_MCI_RX_CTRL        = 0x180Cu;
inline constexpr uint32_t AR_MCI_TX_CTRL        = 0x1810u;
inline constexpr uint32_t AR_MCI_MSG_ATTR_TABLE = 0x1814u;
inline constexpr uint32_t AR_MCI_GPM_0          = 0x1820u;
inline constexpr uint32_t AR_MCI_GPM_1          = 0x1824u;
inline constexpr uint32_t AR_MCI_INTERRUPT_RAW  = 0x1830u;
inline constexpr uint32_t AR_MCI_INTERRUPT_EN   = 0x1834u;
inline constexpr uint32_t AR_BTCOEX_CTRL        = 0x8170u;
inline constexpr uint32_t AR_BTCOEX_WL_WEIGHTS0 = 0x8174u;
inline constexpr uint32_t AR_BTCOEX_WL_WEIGHTS1 = 0x81C4u; // [v4.7 auditado: ath9k]
inline constexpr uint32_t AR_BTCOEX_WL_WEIGHTS2 = 0x817Cu;
inline constexpr uint32_t AR_BTCOEX_WL_WEIGHTS3 = 0x8180u;
inline constexpr uint32_t AR_BTCOEX_CTRL2       = 0x8194u;

// ------------------------------------------------------------------ Host I/F, Reset, Wake, PCIe, SREV
inline constexpr uint32_t AR_RC                 = 0x4000u; // Reset Control
inline constexpr uint32_t AR_RC_AHB             = 0x00000001u;
inline constexpr uint32_t AR_RC_HOSTIF          = 0x00000100u;

inline constexpr uint32_t AR_WA                 = 0x4004u; // PCIe Workarounds
inline constexpr uint32_t AR_WA_AR9565_DEFAULT  = 0x00040683u; // D3_L1_DISABLE + L1_EXIT + bit22

inline constexpr uint32_t AR_PM_STATE           = 0x4008u;
inline constexpr uint32_t AR_PCIE_PM_CTRL       = 0x4014u;
inline constexpr uint32_t AR_PCIE_PM_CTRL_ENA   = 0x00080000u;

inline constexpr uint32_t AR_SREV               = 0x4020u; // Silicon Revision
inline constexpr uint32_t AR_INTR_SYNC_CAUSE    = 0x4028u;
inline constexpr uint32_t AR_INTR_SYNC_ENABLE   = 0x402Cu;
inline constexpr uint32_t AR_INTR_ASYNC_MASK    = 0x4030u;
inline constexpr uint32_t AR_INTR_SYNC_MASK     = 0x4034u;
inline constexpr uint32_t AR_INTR_ASYNC_CAUSE   = 0x4038u;
inline constexpr uint32_t AR_INTR_ASYNC_ENABLE  = 0x403Cu;

inline constexpr uint32_t AR_INTR_MAC_IRQ       = 0x00000002u; // [v4.7 auditado: ath9k]
inline constexpr uint32_t AR_INTR_SYNC_DEFAULT  = 0x00023F60u; // [v4.7 auditado: ath9k]

// RTC (Real-Time Clock / Power Domain / PLL)
inline constexpr uint32_t AR_RTC_RC             = 0x7000u;
inline constexpr uint32_t AR_RTC_RC_MAC_WARM    = 0x00000001u;
inline constexpr uint32_t AR_RTC_RC_MAC_COLD    = 0x00000002u;
inline constexpr uint32_t AR_RTC_RC_COLD_RESET  = 0x00000004u;
inline constexpr uint32_t AR_RTC_RC_WARM_RESET  = 0x00000008u;

inline constexpr uint32_t AR_RTC_PLL_CONTROL    = 0x7014u;
inline constexpr uint32_t AR_RTC_PLL_DIV_MASK   = 0x000003FFu;
inline constexpr uint32_t AR_RTC_PLL_REFDIV_SH  = 10u;
inline constexpr uint32_t AR_RTC_PLL_CLKSEL_SH  = 14u;
inline constexpr uint32_t AR_RTC_PLL_BYPASS     = 0x00010000u;

inline constexpr uint32_t AR_RTC_RESET          = 0x7040u;
inline constexpr uint32_t AR_RTC_RESET_EN       = 0x00000001u;

inline constexpr uint32_t AR_RTC_STATUS         = 0x7044u;
inline constexpr uint32_t AR_RTC_STATUS_M       = 0x0000000Fu; // [v4.7 auditado: ath9k]
inline constexpr uint32_t AR_RTC_STATUS_SHUTDN  = 0x00000001u;
inline constexpr uint32_t AR_RTC_STATUS_ON      = 0x00000002u;
inline constexpr uint32_t AR_RTC_STATUS_SLEEP   = 0x00000004u;
inline constexpr uint32_t AR_RTC_STATUS_WAKEUP  = 0x00000008u;

inline constexpr uint32_t AR_RTC_SLEEP_CLK      = 0x7048u;
inline constexpr uint32_t AR_RTC_FORCE_WAKE     = 0x704Cu;
inline constexpr uint32_t AR_RTC_FORCE_WAKE_EN  = 0x00000001u;
inline constexpr uint32_t AR_RTC_FORCE_WAKE_INT = 0x00000002u;
inline constexpr uint32_t AR_RTC_KEEP_AWAKE     = 0x7050u;

// ------------------------------------------------------------------ MAC Station / Filter / TSF / KeyCache
inline constexpr uint32_t AR_STA_ID0            = 0x8000u;
inline constexpr uint32_t AR_STA_ID1            = 0x8004u;
inline constexpr uint32_t AR_STA_ID1_SADH_MASK  = 0x0000FFFFu;
inline constexpr uint32_t AR_STA_ID1_STA_AP     = 0x00010000u;
inline constexpr uint32_t AR_STA_ID1_ADHOC      = 0x00020000u;
inline constexpr uint32_t AR_STA_ID1_PWR_SAV    = 0x00040000u;
inline constexpr uint32_t AR_STA_ID1_KSRCHDIS   = 0x00080000u;
inline constexpr uint32_t AR_STA_ID1_CRPT_MIC   = 0x08000000u;
inline constexpr uint32_t AR_STA_ID1_KSRCH_MODE = 0x10000000u;

inline constexpr uint32_t AR_BSS_ID0            = 0x8008u;
inline constexpr uint32_t AR_BSS_ID1            = 0x800Cu;
inline constexpr uint32_t AR_BSS_ID1_AID_SHIFT  = 16u;

inline constexpr uint32_t AR_TIME_OUT           = 0x8014u;
inline constexpr uint32_t AR_RSSI_THR           = 0x8018u;
inline constexpr uint32_t AR_USEC               = 0x801Cu;
inline constexpr uint32_t AR_RESET_TSF          = 0x8020u;
inline constexpr uint32_t AR_MAX_CFP_DUR        = 0x8038u;

inline constexpr uint32_t AR_RX_FILTER          = 0x803Cu;
inline constexpr uint32_t AR_RX_FILTER_UCAST    = 0x00000001u;
inline constexpr uint32_t AR_RX_FILTER_MCAST    = 0x00000002u;
inline constexpr uint32_t AR_RX_FILTER_BCAST    = 0x00000004u;
inline constexpr uint32_t AR_RX_FILTER_CONTROL  = 0x00000008u;
inline constexpr uint32_t AR_RX_FILTER_BEACON   = 0x00000010u;
inline constexpr uint32_t AR_RX_FILTER_PROM     = 0x00000020u;
inline constexpr uint32_t AR_RX_FILTER_PROBEREQ = 0x00000080u;
inline constexpr uint32_t AR_RX_FILTER_MYBEACON = 0x00000200u;

inline constexpr uint32_t AR_MCAST_FIL0         = 0x8040u;
inline constexpr uint32_t AR_MCAST_FIL1         = 0x8044u;

inline constexpr uint32_t AR_DIAG_SW            = 0x8048u;
inline constexpr uint32_t AR_DIAG_CACHE_ACK     = 0x00000001u;
inline constexpr uint32_t AR_DIAG_ACK_DIS       = 0x00000002u;
inline constexpr uint32_t AR_DIAG_CTS_DIS       = 0x00000004u;
inline constexpr uint32_t AR_DIAG_ENCRYPT_DIS   = 0x00000008u;
inline constexpr uint32_t AR_DIAG_DECRYPT_DIS   = 0x00000010u;
inline constexpr uint32_t AR_DIAG_RX_DIS        = 0x00000020u;
inline constexpr uint32_t AR_DIAG_RX_ABORT      = 0x02000000u;

inline constexpr uint32_t AR_TSF_L32            = 0x804Cu;
inline constexpr uint32_t AR_TSF_U32            = 0x8050u;
inline constexpr uint32_t AR_PHY_ERR            = 0x810Cu;
inline constexpr uint32_t AR_PHY_ERR_1          = 0x812Cu; // OFDM timing error count
inline constexpr uint32_t AR_PHY_ERR_2          = 0x8134u; // CCK timing error count
inline constexpr uint32_t AR_PHY_ERR_MASK_1     = 0x8130u;
inline constexpr uint32_t AR_PHY_ERR_MASK_2     = 0x8138u;

inline constexpr uint32_t AR_KEYTABLE_BASE      = 0x8800u; // 128 entradas * 32 bytes (8 dwords)
inline constexpr uint32_t AR_KEYTABLE_SIZE      = 128u;
inline constexpr uint32_t AR_KEYTABLE_TYPE_WEP40  = 0x00u;
inline constexpr uint32_t AR_KEYTABLE_TYPE_WEP104 = 0x01u;
inline constexpr uint32_t AR_KEYTABLE_TYPE_WEP128 = 0x03u;
inline constexpr uint32_t AR_KEYTABLE_TYPE_TKIP   = 0x04u;
inline constexpr uint32_t AR_KEYTABLE_TYPE_AES    = 0x05u; // CCMP-128
inline constexpr uint32_t AR_KEYTABLE_TYPE_CLR    = 0x07u;
inline constexpr uint32_t AR_KEYTABLE_VALID       = 0x00008000u;

// ------------------------------------------------------------------ PHY / Baseband / RF (AR9565 / Osprey)
inline constexpr uint32_t AR_PHY_ACTIVE         = 0xA20Cu; // [v4.7 auditado: ath9k]
inline constexpr uint32_t AR_PHY_ACTIVE_EN      = 0x00000001u;
inline constexpr uint32_t AR_PHY_ACTIVE_DIS     = 0x00000000u;

inline constexpr uint32_t AR_PHY_GEN_CTRL       = 0x9804u; // HT20/HT40, SGI, Dyn2040
inline constexpr uint32_t AR_PHY_GC_HT_EN       = 0x00000004u;
inline constexpr uint32_t AR_PHY_GC_SHORT_GI_40 = 0x00000020u;
inline constexpr uint32_t AR_PHY_GC_DYN2040_EN  = 0x00000040u;
inline constexpr uint32_t AR_PHY_GC_DYN2040_PRI = 0x00000080u;
inline constexpr uint32_t AR_PHY_GC_GF_DETECT   = 0x00000200u;

inline constexpr uint32_t AR_PHY_TIMING2        = 0x9810u;
inline constexpr uint32_t AR_PHY_TIMING3        = 0x9814u;
inline constexpr uint32_t AR_PHY_CHIP_ID        = 0x9818u;
inline constexpr uint32_t AR_PHY_TIMING4        = 0x980Cu; // [v4.7 auditado: ath9k] // IQ cal control
inline constexpr uint32_t AR_PHY_TIMING4_IQCAL_LOG_COUNT_MAX = 0x0000000Fu;
inline constexpr uint32_t AR_PHY_TIMING4_DO_CAL = 0x00010000u;

inline constexpr uint32_t AR_PHY_TIMING5        = 0x9824u;
inline constexpr uint32_t AR_PHY_SFCORR         = 0x9824u; // [v4.7 auditado: ath9k]
inline constexpr uint32_t AR_PHY_SFCORR_LOW     = 0x986Cu;
inline constexpr uint32_t AR_PHY_SFCORR_EXT     = 0x98C0u;

inline constexpr uint32_t AR_PHY_AGC_CONTROL    = 0xA2C4u; // [v4.7 auditado: ath9k]
inline constexpr uint32_t AR_PHY_AGC_CONTROL_CAL = 0x00000001u;
inline constexpr uint32_t AR_PHY_AGC_CONTROL_NF  = 0x00000002u;
inline constexpr uint32_t AR_PHY_AGC_CONTROL_NO_UPDATE_NF = 0x00020000u;

inline constexpr uint32_t AR_PHY_CCA0           = 0x9E1Cu; // [v4.7 auditado: ath9k] // Chain 0 Noise Floor (bits 1..9 signed)
inline constexpr uint32_t AR_PHY_MINCCA_PWR_SH  = 20u; // [v4.7 auditado: ath9k]
inline constexpr uint32_t AR_PHY_MINCCA_PWR_MSK = 0x000001FFu;

inline constexpr uint32_t AR_PHY_RESTART        = 0x9920u;
inline constexpr uint32_t AR_PHY_RESTART_DIV_GC = 0x001C0000u;
inline constexpr uint32_t AR_PHY_RX_CHAINMASK   = 0x99A4u;
inline constexpr uint32_t AR_PHY_CAL_CHAINMASK  = 0x99C0u;
inline constexpr uint32_t AR_PHY_SELF_GEN_MASK  = 0x8328u;
inline constexpr uint32_t AR_PHY_ANALOG_SWAP    = 0xA268u;

inline constexpr uint32_t AR_PHY_MODE           = 0xA200u;
inline constexpr uint32_t AR_PHY_MODE_OFDM      = 0x00000000u;
inline constexpr uint32_t AR_PHY_MODE_CCK       = 0x00000001u;
inline constexpr uint32_t AR_PHY_MODE_DYNAMIC   = 0x00000004u;
inline constexpr uint32_t AR_PHY_MODE_DYN_CCK   = 0x00000040u;

inline constexpr uint32_t AR_PHY_CCK_DETECT     = 0xA208u;
inline constexpr uint32_t AR_PHY_SPUR_REG       = 0x994Cu;
inline constexpr uint32_t AR_PHY_TIMING11       = 0x9958u;
inline constexpr uint32_t AR_PHY_FIND_SIG       = 0x9E10u; // [v4.7 auditado: ath9k]
inline constexpr uint32_t AR_PHY_FIND_SIG_LOW   = 0x985Cu;

// TX Power per-rate registers (half-dBm units, 4 rates packed per 32-bit reg)
inline constexpr uint32_t AR_PHY_POWER_TX_RATE1 = 0xA3C0u; // OFDM 6,9,12,18
inline constexpr uint32_t AR_PHY_POWER_TX_RATE2 = 0xA3C4u; // OFDM 24,36,48,54
inline constexpr uint32_t AR_PHY_POWER_TX_RATE3 = 0xA3C8u; // CCK 1L,2L,2S,5.5L
inline constexpr uint32_t AR_PHY_POWER_TX_RATE4 = 0xA3CCu; // CCK 5.5S,11L,11S,XR
inline constexpr uint32_t AR_PHY_POWER_TX_RATE5 = 0xA3D0u; // HT20 MCS 0..3
inline constexpr uint32_t AR_PHY_POWER_TX_RATE6 = 0xA3D4u; // HT20 MCS 4..7
inline constexpr uint32_t AR_PHY_POWER_TX_RATE7 = 0xA3D8u; // HT40 MCS 0..3
inline constexpr uint32_t AR_PHY_POWER_TX_RATE8 = 0xA3DCu; // HT40 MCS 4..7
inline constexpr uint32_t AR_PHY_POWER_TX_SUB   = 0xA3E0u;

// Calibracao TX/RX IQ e DC Offset (AR9565 chain 0)
inline constexpr uint32_t AR_PHY_RX_IQCAL_CORR_B0 = 0x98DCu; // [v4.7 auditado: ath9k]
inline constexpr uint32_t AR_PHY_TX_IQCAL_CONTROL_0 = 0xA644u; // [v4.7 auditado: ath9k]
inline constexpr uint32_t AR_PHY_TX_IQCAL_STATUS_B0 = 0x9C8Cu;
inline constexpr uint32_t AR_PHY_CL_CAL_CTL       = 0xA2D8u; // [v4.7 auditado: ath9k]
inline constexpr uint32_t AR_PHY_DC_OFFSET_CTL    = 0x9CE0u;

// RF Synthesizer (AR9565 65nm/40nm Ch0 Synth)
inline constexpr uint32_t AR_PHY_SYNTH_CONTROL    = 0x16080u;
inline constexpr uint32_t AR_PHY_SYNTH_FRAC       = 0x16084u;
inline constexpr uint32_t AR_PHY_SYNTH_MODE       = 0x16088u;
inline constexpr uint32_t AR_PHY_RF_BIAS1         = 0x16090u;
inline constexpr uint32_t AR_PHY_RF_LNA_CTRL      = 0x160A0u;

// ------------------------------------------------------------------ OTP / EEPROM
inline constexpr uint32_t AR_OTP_BASE           = 0x14000u; // 4 KiB OTP (1024 dwords)
inline constexpr uint32_t AR_OTP_SIZE_BYTES     = 4096u;
inline constexpr uint32_t AR_OTP_STATUS         = 0x15F18u;
inline constexpr uint32_t AR_OTP_STATUS_TYPE    = 0x00000007u;
inline constexpr uint32_t AR_OTP_STATUS_VALID   = 0x00000004u;
inline constexpr uint32_t AR_OTP_CTRL           = 0x15F1Cu;

// ------------------------------------------------------------------ Descritores de hardware EDMA (AR9300/AR9565)
inline constexpr uint32_t AR_DESC_ID_ATHEROS    = 0x168Cu;

// Descritor de controle TX (23 dwords = 92 bytes, alinhado em 128 bytes para DMA).
struct alignas(128) TxDesc {
    uint32_t ds_info;       // [31:16] = 0x168C (vendor), [15:8] = tx_qcu, [7:0] = desc_len (23)
    uint32_t ds_link;       // Proximo descritor fisico (0 = fim da cadeia)
    uint32_t ds_data0;      // Endereco fisico do buffer 0
    uint32_t ds_ctl3;       // [27:16] = buf0_len
    uint32_t ds_data1;      // Buffer 1 (0 se nao usado)
    uint32_t ds_ctl5;       // [27:16] = buf1_len
    uint32_t ds_data2;
    uint32_t ds_ctl7;
    uint32_t ds_data3;
    uint32_t ds_ctl9;
    uint32_t ds_ctl10;      // Reservado / checksum
    uint32_t ds_ctl11;      // Frame len [11:0], TxPower [21:16], NoAck [24], IntReq [29], RtsEna [31]
    uint32_t ds_ctl12;      // Frame type [23:20], KeyIdx [12:0] valid [13]
    uint32_t ds_ctl13;      // Multi-rate retry tries: tries0[19:16], tries1[23:20], tries2[27:24], tries3[31:28]
    uint32_t ds_ctl14;      // Multi-rate retry rates: rate0[7:0], rate1[15:8], rate2[23:16], rate3[31:24]
    uint32_t ds_ctl15;      // Packet duration series 0 [14:0] e series 1 [30:16]
    uint32_t ds_ctl16;      // Packet duration series 2 [14:0] e series 3 [30:16]
    uint32_t ds_ctl17;      // EncType [28:26], AggrLen, PadDelim
    uint32_t ds_ctl18;      // 20/40 MHz + SGI + ChainSel por serie
    uint32_t ds_ctl19;      // RTS/CTS rate + antenna 0
    uint32_t ds_ctl20;      // TX power series 1..3
    uint32_t ds_ctl21;      // Antenna 1
    uint32_t ds_ctl22;      // Antenna 2
};
static_assert(sizeof(TxDesc) == 128, "TxDesc deve ocupar 128 bytes alinhados");

// Bits de ds_ctl11
inline constexpr uint32_t TXCTL11_FRAME_LEN_M   = 0x00000FFFu;
inline constexpr uint32_t TXCTL11_XMIT_PWR_SH   = 16u;
inline constexpr uint32_t TXCTL11_NO_ACK        = 0x01000000u;
inline constexpr uint32_t TXCTL11_TX_INT_REQ    = 0x20000000u;
inline constexpr uint32_t TXCTL11_RTS_ENA       = 0x80000000u;

// Bits de ds_ctl12
inline constexpr uint32_t TXCTL12_KEYIDX_M      = 0x0000007Fu;
inline constexpr uint32_t TXCTL12_KEYIDX_VALID  = 0x00002000u;
inline constexpr uint32_t TXCTL12_FTYPE_SH      = 20u;
inline constexpr uint32_t TXCTL12_FTYPE_NORMAL  = 0u;
inline constexpr uint32_t TXCTL12_FTYPE_BEACON  = 1u;
inline constexpr uint32_t TXCTL12_FTYPE_PROBER  = 2u;

// Descritor de status TX (escrito pelo hardware no TX Status Ring, 9 dwords = 36 bytes, alinhado em 64 B).
struct alignas(64) TxStatus {
    uint32_t ds_info;       // [31:16] = 0x168C, [15:8] = qcu, [7:0] = 9
    uint32_t status1;       // DescID / BA status
    uint32_t status2;       // TxTimestamp
    uint32_t status3;       // FrmXmitOK [1], ExcessiveRetries [2], Fifounderrun [4], Filtered [8]
    uint32_t status4;       // RTSFailCnt [3:0], DataFailCnt [7:4], FinalTSIdx [22:21]
    uint32_t status5;       // AckRssi [7:0]
    uint32_t status6;       // BA Bitmap low
    uint32_t status7;       // BA Bitmap high
    uint32_t status8;       // TxDone [0], SeqNum [12:1]
};
static_assert(sizeof(TxStatus) == 64, "TxStatus deve ocupar 64 bytes alinhados");

inline constexpr uint32_t TXS3_FRM_XMIT_OK      = 0x00000002u;
inline constexpr uint32_t TXS3_EXCESSIVE_RETRY  = 0x00000004u;
inline constexpr uint32_t TXS3_FIFO_UNDERRUN    = 0x00000010u;
inline constexpr uint32_t TXS8_TX_DONE          = 0x00000001u;

// Cabecalho de status RX EDMA (12 dwords = 48 bytes no inicio de CADA buffer RX).
// O quadro 802.11 recebido comeca imediatamente no offset 48 (sizeof(RxStatus)).
struct alignas(16) RxStatus {
    uint32_t ds_info;       // [31:16] = 0x168C, [7:0] = 12
    uint32_t status1;       // RSSI ant00 [7:0], ant01 [15:8], ant02 [23:16]
    uint32_t status2;       // DataLen [11:0]
    uint32_t status3;       // RxTimestamp
    uint32_t status4;       // RxRate [31:24], GI [23], 20/40 [22]
    uint32_t status5;       // RSSI combined [31:24]
    uint32_t status6;       // EVM0
    uint32_t status7;       // EVM1
    uint32_t status8;       // EVM2
    uint32_t status9;       // EVM3
    uint32_t status10;      // EVM4
    uint32_t status11;      // RxDone [0], RxFrameOK [1], CRCErr [2], DecryptCRCErr [3], PhyErr [4], MIC [5], KeyIdxValid [8], KeyIdx [15:9]
};
static_assert(sizeof(RxStatus) == 48, "RxStatus EDMA tem exatamente 48 bytes");

inline constexpr uint32_t RXS2_DATA_LEN_M       = 0x00000FFFu;
inline constexpr uint32_t RXS11_RX_DONE         = 0x00000001u;
inline constexpr uint32_t RXS11_RX_FRAME_OK     = 0x00000002u;
inline constexpr uint32_t RXS11_CRC_ERR         = 0x00000004u;
inline constexpr uint32_t RXS11_DECRYPT_CRC_ERR = 0x00000008u;
inline constexpr uint32_t RXS11_PHY_ERR         = 0x00000010u;
inline constexpr uint32_t RXS11_MICHAEL_ERR     = 0x00000020u;
inline constexpr uint32_t RXS11_KEY_IDX_VALID   = 0x00000100u;

// ------------------------------------------------------------------ Interface MMIO + Tempo
struct HalIo {
    void* ctx = nullptr;
    uint32_t (*rd32)(void* ctx, uint32_t reg) = nullptr;
    void     (*wr32)(void* ctx, uint32_t reg, uint32_t val) = nullptr;
    void     (*udelay)(void* ctx, uint32_t us) = nullptr;
};

inline uint32_t reg_read(const HalIo& io, uint32_t reg) {
    return io.rd32 ? io.rd32(io.ctx, reg) : 0xFFFFFFFFu;
}
inline void reg_write(const HalIo& io, uint32_t reg, uint32_t val) {
    if (io.wr32) io.wr32(io.ctx, reg, val);
}
inline void reg_rmw(const HalIo& io, uint32_t reg, uint32_t clear_mask, uint32_t set_mask) {
    uint32_t v = reg_read(io, reg);
    reg_write(io, reg, (v & ~clear_mask) | set_mask);
}
inline void udelay(const HalIo& io, uint32_t us) {
    if (io.udelay) io.udelay(io.ctx, us);
}
inline bool reg_wait(const HalIo& io, uint32_t reg, uint32_t mask, uint32_t want, uint32_t timeout_us, uint32_t step_us = 10u) {
    uint32_t elapsed = 0;
    while (elapsed <= timeout_us) {
        if ((reg_read(io, reg) & mask) == want) return true;
        udelay(io, step_us);
        elapsed += step_us;
    }
    return false;
}

} // namespace qca9565
