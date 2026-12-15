/*------------------------------------------------------------
(C) Copyright [2006-2008] Marvell International Ltd.
All Rights Reserved
------------------------------------------------------------*/

/************************************************************************//*                                                                      */
/* Title: Application Communication IPC Driver                          */
/*                                                                      */
/* Filename: acipc_hw.h                                                 */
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

#if !(defined _ACIPC_HW_H_)
#define _ACIPC_HW_H_
/*----------- Global defines -------------------------------------------------*/

#if (defined _TAVOR_BOERNE_)
	#if defined(PHS_SW_DEMO_TTC) || defined(PHS_SW_TTC_AP)
		#define ACIPC_REG_BASE 0xD401D004
#else 
#define ACIPC_REG_BASE 0x42403004
#endif
#else
	#ifdef PHS_SW_DEMO_TTC
#if defined(EDEN_1928) || defined(NEZHA3_1826)
		#define ACIPC_REG_BASE 0xD0220024
#else
		#define ACIPC_REG_BASE 0xD401D804
#endif
#else 
#define ACIPC_REG_BASE 0xF0240024
#endif
#endif


/*----------- Global type definitions ----------------------------------------*/
typedef struct  
{
	UINT32 WDR;
	UINT32 ISRW;
	UINT32 ICR;
	UINT32 IIR;
	UINT32 RDR;
}ACIPC_HWRegisterS;


#endif /* _ACIPC_HW_H_*/