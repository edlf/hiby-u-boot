/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * SPI NAND chips the X1600 SPL knows
 *
 * Copied from the vendor U-Boot 2013.07 SDK's generated
 * include/generated/sfc_nand_params.h (tools/ingenic-tools/
 * sfc_nand_params), unchanged apart from this comment, the include guard,
 * "const" and the W25N04KV ECC status below: manufacturer and device
 * ID, page size, column address bytes and how to spot an uncorrectable
 * ECC error in the status register (field at ecc_bit, bit_counts wide,
 * equal to one of eccerrstatus[]).
 */

#ifndef __X1600_SPL_NAND_PARAMS_H__
#define __X1600_SPL_NAND_PARAMS_H__

static const struct spl_nand_param nand_param[] = {
		 {
			 .id_manufactory = 0x9b,
			 .device_id = 0x12,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x00,
			 .bit_counts = 0x00,
			 .eccstat_count = 0x00,
			 .eccerrstatus = {}
		 },
		 {
			 .id_manufactory = 0xe5,
			 .device_id = 0x71,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xe5,
			 .device_id = 0x72,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xe5,
			 .device_id = 0xf2,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x03,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xe5,
			 .device_id = 0x21,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xe5,
			 .device_id = 0x22,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xe5,
			 .device_id = 0xf1,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x03,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xa1,
			 .device_id = 0xe4,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x02,
			 .eccerrstatus = {0x02, 0x03, }
		 },
		 {
			 .id_manufactory = 0xa1,
			 .device_id = 0xe5,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x02,
			 .eccerrstatus = {0x02, 0x03, }
		 },
		 {
			 .id_manufactory = 0xcd,
			 .device_id = 0xa1,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x03,
			 .eccstat_count = 0x02,
			 .eccerrstatus = {0x07, 0x02, }
		 },
		 {
			 .id_manufactory = 0xcd,
			 .device_id = 0xb1,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x03,
			 .eccstat_count = 0x02,
			 .eccerrstatus = {0x07, 0x02, }
		 },
		 {
			 .id_manufactory = 0xcd,
			 .device_id = 0xeb,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xcd,
			 .device_id = 0xea,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xcd,
			 .device_id = 0x71,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x02,
			 .eccerrstatus = {0x02, 0x03, }
		 },
		 {
			 .id_manufactory = 0xcd,
			 .device_id = 0x70,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x02,
			 .eccerrstatus = {0x02, 0x03, }
		 },
		 {
			 .id_manufactory = 0xcd,
			 .device_id = 0x72,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x02,
			 .eccerrstatus = {0x02, 0x03, }
		 },
		 {
			 .id_manufactory = 0xcd,
			 .device_id = 0x53,
			 .pagesize = 4096,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x03,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x07, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0xd1,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0xd2,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0xd4,
			 .pagesize = 4096,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0x51,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0x52,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0x32,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0x55,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0x92,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0x91,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0x95,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0xa1,
			 .pagesize = 2048,
			 .addrlen = 0x03,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x03,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x07, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0xb1,
			 .pagesize = 2048,
			 .addrlen = 0x03,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x03,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x07, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0xb2,
			 .pagesize = 2048,
			 .addrlen = 0x03,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x03,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x07, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0xb468,
			 .pagesize = 4096,
			 .addrlen = 0x03,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x03,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x07, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0x61,
			 .pagesize = 2048,
			 .addrlen = 0x03,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x03,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x07, }
		 },
		 {
			 .id_manufactory = 0xc8,
			 .device_id = 0x21,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0x01,
			 .device_id = 0x15,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x02,
			 .eccerrstatus = {0x02, 0x03, }
		 },
		 {
			 .id_manufactory = 0xc2,
			 .device_id = 0x12,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xc2,
			 .device_id = 0x22,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xc2,
			 .device_id = 0x26,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xc2,
			 .device_id = 0x37,
			 .pagesize = 4096,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xc2,
			 .device_id = 0xa6,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0x98,
			 .device_id = 0xc2,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0x98,
			 .device_id = 0xed,
			 .pagesize = 4096,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xef,
			 .device_id = 0xaa21,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x02,
			 .eccerrstatus = {0x02, 0x03, }
		 },
		 {
			 .id_manufactory = 0xef,
			 .device_id = 0xaa22,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x02,
			 .eccerrstatus = {0x02, 0x03, }
		 },
		 {
			 .id_manufactory = 0xef,
			 .device_id = 0xaa23,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 /*
			  * W25N04KV: ECC status 11b is 5 to 8 bit flips
			  * corrected, not an error (as the kernel's
			  * winbond_nand.c and mainline winbond.c read it).
			  * The vendor table's {0x02, 0x03} made the SPL
			  * skip a readable U-Boot block as bad.
			  */
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xef,
			 .device_id = 0xab21,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x02,
			 .eccerrstatus = {0x02, 0x03, }
		 },
		 {
			 .id_manufactory = 0xef,
			 .device_id = 0xae21,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x01,
			 .eccstat_count = 0x02,
			 .eccerrstatus = {0x02, 0x03, }
		 },
		 {
			 .id_manufactory = 0x9c,
			 .device_id = 0x01,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x03, }
		 },
		 {
			 .id_manufactory = 0x9c,
			 .device_id = 0xa1,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x03, }
		 },
		 {
			 .id_manufactory = 0x9c,
			 .device_id = 0xb1,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x03, }
		 },
		 {
			 .id_manufactory = 0x0b,
			 .device_id = 0xf2,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x03,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0x0b,
			 .device_id = 0x11,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x04,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x0f, }
		 },
		 {
			 .id_manufactory = 0x0b,
			 .device_id = 0x12,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x04,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x0f, }
		 },
		 {
			 .id_manufactory = 0x0b,
			 .device_id = 0x32,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x04,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0x2c,
			 .device_id = 0x24,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x03,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xa1,
			 .device_id = 0xe1,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xa1,
			 .device_id = 0xe2,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xa1,
			 .device_id = 0xc1,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xc9,
			 .device_id = 0x21,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x02,
			 .eccerrstatus = {0x02, 0x03, }
		 },
		 {
			 .id_manufactory = 0xc9,
			 .device_id = 0x52,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x02,
			 .eccerrstatus = {0x02, 0x03, }
		 },
		 {
			 .id_manufactory = 0xc9,
			 .device_id = 0xd4,
			 .pagesize = 4096,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x02,
			 .eccerrstatus = {0x02, 0x03, }
		 },
		 {
			 .id_manufactory = 0x5e,
			 .device_id = 0x41,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0x5e,
			 .device_id = 0xc1,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xba,
			 .device_id = 0x71,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
		 {
			 .id_manufactory = 0xba,
			 .device_id = 0x72,
			 .pagesize = 2048,
			 .addrlen = 0x02,
			 .ecc_bit = 0x04,
			 .bit_counts = 0x02,
			 .eccstat_count = 0x01,
			 .eccerrstatus = {0x02, }
		 },
};

#endif /* __X1600_SPL_NAND_PARAMS_H__ */
