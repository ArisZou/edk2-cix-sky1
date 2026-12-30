/** @file

  Copyright (c) 2016-2021, Arm Limited. All rights reserved.<BR>

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#ifndef MM_COMMUNICATE_H_
#define MM_COMMUNICATE_H_

//
// OP-TEE StandaloneMM PTA/TA UUID (1bc61315-4254-4dae-a3ee-6cfdfeabbc83)
//
#define OPTEE_STMM_PTA_GUID \
  { \
    0x1bc61315, 0x4254, 0x4dae, \
    { 0xa3, 0xee, 0x6c, 0xfd, 0xfe, 0xab, 0xbc, 0x83 } \
  }

//
// OP-TEE StandaloneMM PTA command ID for MM communication
//
#define PTA_STMM_CMD_COMMUNICATE  0

//
// Retry policy for transient OP-TEE session/invoke failures
//
#define OPTEE_COMM_MAX_RETRIES  100
#define OPTEE_COMM_RETRY_US     10000

//
// Fixed header size of EFI_MM_COMMUNICATE_HEADER (HeaderGuid + MessageLength)
//
#define MM_COMMUNICATE_HEADER_SIZE \
  (OFFSET_OF (EFI_MM_COMMUNICATE_HEADER, Data))

#endif /* MM_COMMUNICATE_H_ */
