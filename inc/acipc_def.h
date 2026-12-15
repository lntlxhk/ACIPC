/*------------------------------------------------------------
(C) Copyright [2006-2008] Marvell International Ltd.
All Rights Reserved
------------------------------------------------------------*/

/************************************************************************//*                                                                      */
/* Title: Application Communication IPC Driver                          */
/*                                                                      */
/* Filename: acipc_types.h                                             */
/*                                                                      */
/* Author:   Eli Levy                                                   */
/*                                                                      */
/* Project, Target, subsystem: Tavor, Arbel, HAL     			    	*/
/*												                        */
/* Remarks: -                                                           */
/*    										                        	*/
/* Created: 24/12/2006                                                  */
/*                                                                      */
/* Modified:                                                            */
/************************************************************************/

#if !(defined _ACIPC_DEF_H_)
#define _ACIPC_DEF_H_


extern ACIPC_Data	ACIPCdummyReadVar;

/*----------- Global defines -------------------------------------------------*/
#define ACIPC_NUMBER_OF_EVENTS (10)
#define ACIPC_NUMBER_OF_INTERRUPTS (3)
#define ACIPC_INT0_EVENTS (0xff)
#define ACIPC_INT1_EVENTS (ACIPC_DDR_260_READY_REQ)
#define ACIPC_INT2_EVENTS (ACIPC_DDR_READY_REQ)

/*----------- Global macro definitions ---------------------------------------*/
/* for WinCE compatibility*/
#if (defined ENV_STINGER)
#include <Oal_memory.h>
#include "acipc_wince.h"

#define MAP_ADDRESS(physicalAdd, virtualAdd, size)				  \
{   					     									  \
	virtualAdd=(volatile ACIPC_HWRegisterS *)(OALPAtoVA(physicalAdd, FALSE));		  \
}

	#define INTC_CONFIGURE(id,type,trigger,gpio) INTCConfig(id, type, trigger)
	#define INTCBind(id,isr)INTCBind2ISR(id, isr)
#else
#define MAP_ADDRESS(physicalAdd, virtualAdd, size)				  \
{   					     									  \
	virtualAdd=(volatile ACIPC_HWRegisterS *)(physicalAdd);		  \
}

/* use to unify the call to INTCConfigure since the hop/hal APIs don't match ( will be fixed in the future)*/
#if (defined _TAVOR_BOERNE_)
#define INTC_CONFIGURE(id,type,trigger,gpio) INTCConfigure(id, type, trigger, gpio)
#else
#define INTC_CONFIGURE(id,type,trigger,gpio) INTCConfigure(id, type, trigger)
#endif
#endif

/* read IIR*/
#define ACIPC_IIR_READ(IIRVal)				\
{											\
	/* dummy write to latch the IIR value*/	\
	_acipcRegisters->IIR = 0;				\
	(IIRVal) = _acipcRegisters->IIR;		\
}

/* read RDR*/
#define ACIPC_RDR_READ(RDRVal)				\
{											\
	UINT32 tempRDRVal;							\
	do											\
	{											\
		/* dummy write to latch the RDR value*/	\
		_acipcRegisters->RDR = 0;				\
		(tempRDRVal) = _acipcRegisters->RDR;	\
		/*JIRA TP-4537*/						\
		_acipcRegisters->RDR = 0;				\
		(RDRVal) = _acipcRegisters->RDR;		\
	}while (RDRVal!=tempRDRVal);				\
}

/* write ICR */
#define ACIPC_ICR_WRITE(ICRVal)             \
{                                           \
	_acipcRegisters->ICR = (ICRVal);        \
	/* dummy read to latch the ICR value*/  \
    ACIPCdummyReadVar = _acipcRegisters->ICR;            \
}
/* write WDR */
#define ACIPC_WDR_WRITE(WDRVal)             \
{                                           \
	_acipcRegisters->WDR = (WDRVal);        \
}

/* write ISRW */
#define ACIPC_ISRW_WRITE(ISRWVal)           \
{                                           \
	_acipcRegisters->ISRW = (ISRWVal);      \
    /* dummy read to latch the ISRW value*/ \
    ACIPCdummyReadVar = _acipcRegisters->ISRW;           \
}

#endif /*_ACIPC_DEF_H_*/