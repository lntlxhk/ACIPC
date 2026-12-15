/*------------------------------------------------------------
(C) Copyright [2006-2008] Marvell International Ltd.
All Rights Reserved
------------------------------------------------------------*/

/*											                            */
/*                                                                      */
/*  This file and the software in it is furnished under                 */
/*  license and may only be used or copied in accordance with the terms */
/*  of the license. The information in this file is furnished for       */
/*  informational use only, is subject to change without notice, and    */
/*  should not be construed as a commitment by Intel Corporation.       */
/*  Intel Corporation assumes no responsibility or liability for any    */
/*  errors or inaccuracies that may appear in this document or any      */
/*  software that may be provided in association with this document.    */
/*  Except as permitted by such license, no part of this document may   */
/*  be reproduced, stored in a retrieval system, or transmitted in any  */
/*  form or by any means without the express written consent of Intel   */
/*  Corporation.                                                        */
/*                                                                      */
/* Title: Application wince wrapper IPC Driver                          */
/*                                                                      */
/* Filename: acipc_wince.h                                              */
/*                                                                      */
/* Author:   Ran wainstein                                              */
/*                                                                      */
/* Project, Target, subsystem: Tavor, WinCE,BSP     			    	*/
/*												                        */
/* Remarks: -                                                           */
/*    										                        	*/
/* Created: 24/12/2006                                                  */
/*                                                                      */
/* Modified:                                                            */
/************************************************************************/
#if !(defined _ACIPC_WINCE_H_)
#define _ACIPC_WINCE_H_

#include "xllp_intc.h"
#include "xllp_intc.h"
#include "windows.h"


#define INTC_InterruptSources XLLP_INTC_SOURCE_T   //in WinCE, stands for IRQ, which is defined as DWORD
typedef void (*INTC_ISR)(UINT32 );


typedef enum
{
    INTC_RC_OK = 1,
    INTC_RC_INVALID_SRC = -100,
	INTC_RC_NOT_AVAILABLE,
	INTC_RC_NO_ISR_BOUND,
    INTC_RC_ISR_ALREADY_BOUND,
    INTC_RC_BAD_ISR_PARAMETER,
    INTC_RC_NULL_POINTER,
    INTC_RC_PRIORITY_TABLE_ERROR,
	INTC_RC_WRONG_PARAMETER		// cover all cases of wrong configuration setting
}INTC_ReturnCode;

typedef enum
{
    INTC_IRQ = 0,
    INTC_FIQ
}INTC_FastNormal;

typedef enum
{
    INTC_RISING_EDGE = 0,
    INTC_FALLING_EDGE,
    INTC_BOTH_EDGE,
    INTC_HIGH_LEVEL,
    INTC_LOW_LEVEL,
    INTC_BOTH_LEVEL
}INTC_ActivationType;



INTC_ReturnCode INTCEnable(INTC_InterruptSources intSrc);
INTC_ReturnCode INTCDisable(INTC_InterruptSources intSrc);
INTC_ReturnCode INTCConfig(INTC_InterruptSources intSrc,INTC_FastNormal type,INTC_ActivationType trigger);
INTC_ReturnCode INTCBind2ISR(INTC_InterruptSources id, INTC_ISR isr);

#endif  /* _ACIPC_H_ */
