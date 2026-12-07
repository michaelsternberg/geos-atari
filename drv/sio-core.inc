; Atari SIO: polled POKEY transport shared by the GEOS SIO disk drivers
; (drv/siodrv-atari.s, drv/siodrv-big-atari.s)
;
; The including driver provides:
;   SIO_DEVICE	- SIO device ID of the disk drive ($31 for D1:)
;   SioSector	- GEOS track/sector in r1 to SIO sector number in sioAux, error code in X
; and includes drv/sio-vars.inc for the variables.
;
; Besides disk blocks, SioCall gives GEOS applications access to any SIO device (FujiNet's $70 and N: $71,
; printers...) through the same code, at the same (high) speed and with the same speed recovery, see
; drv/sio-call.inc for the entry point.

; the disk drive's SIO device: D<SIO_UNIT>:, or with two drives (SIO_TWO_DRIVES) the one of GEOS's curDrive (8, 9)
.macro SioDiskDevice
.ifdef SIO_TWO_DRIVES
		LDA curDrive
		CLC
		ADC #SIO_DEVICE-8
		STA sioDevice
.else
		LoadB sioDevice, SIO_DEVICE
.endif
.endmacro

;---------------------------------------
_ReadLink:
__ReadBlock:	LDY #0
		LDA #SIO_CMD_READ
		BNE SioBlock
;---------------------------------------
__WriteBlock:	LDY #0
		LDA #SIO_CMD_PUT
		BNE SioBlock
;---------------------------------------
; called after WriteBlock (when verifyFlag is set), read back and compare with (r4)
__VerWriteBlock:
		LDY #$ff
		LDA #SIO_CMD_READ
;---------------------------------------
; A - SIO command, Y - $ff to compare read data with (r4) instead of storing it
; r1 - track and sector, r4 - buffer
; returns error code in X (and A)
SioBlock:	STY sioVerify
		STA sioCommand
		JSR SioSector
		bnex @end
		SioDiskDevice
		LDX #SIO_DIR_READ
		LDA sioCommand
		CMP #SIO_CMD_PUT
		BNE :+
		LDX #SIO_DIR_WRITE
:		STX sioDir
		LoadB sioLen, 0			; 256 bytes
		LoadB sioPages, 0
		LoadB sioCmplRep, 1
		LoadB sioRetry, SIO_RETRIES
		LoadB sioAnyErr, $ff		; a disk block can be transferred again after any error
		JSR SioRun
@end:		TXA
		RTS

.import _DoKeyboardScan

;---------------------------------------
; run the command set up in sioFrame/sioDir/sioLen/sioCmplRep/sioRetry/sioAnyErr with (r4) as buffer
; with interrupts off and NMIs only counting frames, switching to high speed first when the drive has one
; returns error code in X
SioRun:		PHP
		SEI
		LDA POKEY_KBCODE		; the last key: one pressed during the transfer changes it
		STA sioKey
		LDA POKEY_IRQST			; a key whose interrupt waits (bit 6 0): the transfer's IRQEN cancels it
		STA sioIrqSt
		LDA interrupt_lock		; keep the caller's lock (BAM access in banked RAM holds it)
		PHA
		; NMI handler will only count frames, it's needed for timeouts
		LoadB interrupt_lock, $ff
		LDA sioDiv			; at 19200 while the drive may have high speed?
		CMP #POKEY_SIO_19200
		BNE @retry
		CMP sioHsDiv
		BEQ @retry
		JSR SioHighSpeed
@retry:		JSR SioTransfer
		beqx @done
		CPX #DEV_NOT_FOUND		; no answer: a device not there, one without high speed, or the bus out of step
		BNE :+
		JSR SioNoAnswer
		JMP @again
:		BIT sioAnyErr			; otherwise only disk blocks are sent again
		BPL @done
@again:		DEC sioRetry
		BNE @retry
@done:		JSR SioIdle
		JSR SioMendPointer		; (while the NMI only counts frames: it moves the pointer, not in the middle)
		PLA
		STA interrupt_lock
		; the keyboard interrupt is off during a transfer, but POKEY goes on scanning (SKCTL keeps its bits 0-1):
		; a key pressed meanwhile is in KBCODE. It's taken now, once, as its interrupt would have: also one whose
		; interrupt was waiting when the transfer began (cancelled since), or came since SioIdle switched it on
		; again (cancelled here, or it would come twice). The same key twice within one transfer is only one.
		LDA POKEY_KBCODE
		CMP sioKey
		BNE @key
		LDA sioIrqSt
		AND POKEY_IRQST
		AND #%01000000			; (the keyboard's bit: 0 in either, a key)
		BNE @nokey
@key:		LoadB POKEY_IRQEN, 0		; no waiting keyboard interrupt
		LoadB POKEY_IRQEN, POKEY_IRQ_KBD
		TXA
		PHA
		JSR _DoKeyboardScan
		PLA
		TAX
@nokey:		PLP
		RTS

;---------------------------------------
; the mouse pointer drawn again where it is, when it's shown. The players' memory is the C64's colour matrix,
; which DeskTop clears or colours while it reads a page's icons, one transfer after another; the NMI, which mends
; the pointer (PosSprite), only counts frames during a transfer. Called before interrupt_lock is put back: an NMI
; moving the pointer in the middle of the copy would leave its rest at the old place, a second pointer. X, Y kept
.import curEnable, curYPos0, Player0Data, spr0pic, GTIA_Y_POS_OFF
SioMendPointer:	LDA curEnable			; player 0's
		BEQ @rts
		TXA
		PHA
		TYA
		PHA
		LDA curYPos0
		CLC
		ADC #<GTIA_Y_POS_OFF
		TAX
		LDY #0
:		LDA spr0pic,Y			; (DrawSprite's column of the pointer's picture)
		STA Player0Data,X
		INX
		BEQ :+				; the end of the player's memory
		INY
		CPY #21
		BNE :-
:		PLA
		TAY
		PLA
		TAX
@rts:		RTS

;---------------------------------------
; '?' to the drive (D<SIO_UNIT>:, which GEOS booted from) at sioDiv, A times while it doesn't answer; the answer
; (the drive's high speed divisor) in sioReply. Returns the error in X: 0 answered, DEV_NOT_FOUND no answer, others
; (a NAK) answered without high speed. The command being run (sioState) and r4 are kept
SioQuery:	PHA
		LDY #SIO_STATE_LEN-1
:		LDA sioState,y
		STA sioSave,y
		DEY
		BPL :-
		PLA				; (before r4 goes on the stack)
		STA sioRetry
		PushW r4
		LoadW r4, sioReply
		LoadB sioDevice, SIO_DEVICE
		LoadB sioCommand, SIO_CMD_HSINDEX
		LoadB sioVerify, 0
		LoadB sioDir, SIO_DIR_READ
		LoadB sioLen, 1
		LoadB sioPages, 0
		LoadB sioCmplRep, 1
@retry:		JSR SioTransfer
		CPX #DEV_NOT_FOUND
		BNE @end
		DEC sioRetry
		BNE @retry
@end:		PopW r4
		LDY #SIO_STATE_LEN-1
:		LDA sioSave,y
		STA sioState,y
		DEY
		BPL :-
		RTS

;---------------------------------------
; ask the drive for its high speed ('?') at sioDiv (always 19200: FujiNet answers and switches to high speed), set sioHsDiv and sioDiv to it; a NAK: no high speed, 19200
; for good. Without an answer (or with a bad one) sioDiv is 19200 (FujiNet goes there after two frames it can't read), and a high speed
; found before is kept: the next transfer asks again. The command being run (sioState) and r4 are kept
SioHighSpeed:	LDA #SIO_RETRIES		; FujiNet still at high speed takes two frames to come back
		JSR SioQuery
		beqx @got
		CPX #INV_TRACK
		BEQ @none			; NAK: no high speed
		LDA sioHsDiv			; no answer, or a bad data frame: keep the high speed found before
		CMP #$ff
		BNE @slow
@none:		LoadB sioHsDiv, POKEY_SIO_19200
@slow:		LoadB sioDiv, POKEY_SIO_19200
		RTS
@got:		LDA sioReply
		STA sioHsDiv
		STA sioDiv
		RTS

;---------------------------------------
; a command frame got no answer: the speed for the next try. FujiNet counts every command frame it can't read (one
; sent at 19200 while it's at high speed) and switches speed at the second, and on real hardware the count never
; goes back to 0 on a good frame. So the speed isn't switched on a guess, as it was, when the bus is in step and the
; device isn't there (an empty D2:): FujiNet would go to the other speed and the next command fail.
;   at high speed: '?' once to the drive at high speed; answered, the bus is in step: the device may be one
;     without high speed (a printer, a stock drive), 19200 next (answering '?' switched FujiNet to 19200). No answer: the bus is out of step, '?' at 19200
;   at 19200: back to high speed through '?' at 19200: FujiNet answers it only at 19200, and switches to high speed
; with no high speed, nothing changes. X is kept
SioNoAnswer:	TXA
		PHA
		LDA sioHsDiv
		CMP #POKEY_SIO_19200
		BEQ @end
		LDA sioDiv
		CMP #POKEY_SIO_19200
		BEQ @sync			; tried at 19200
		LDA #1
		JSR SioQuery
		LoadB sioDiv, POKEY_SIO_19200
		CPX #DEV_NOT_FOUND
		BNE @end			; the drive answered: 19200 next
@sync:		JSR SioHighSpeed
@end:		PLA
		TAX
		RTS

;---------------------------------------
; single attempt of SIO command from sioFrame, returns error code in X
SioTransfer:
		LoadB POKEY_AUDCTL, POKEY_AUDCTL_SIO
		MoveB sioDiv, POKEY_AUDF3	; 19200 or high speed
		LoadB POKEY_AUDF4, 0
		LDA #$a0			; pure tone, no volume
		STA POKEY_AUDC3
		STA POKEY_AUDC4

		; command frame
		LoadB PIA_PBCTL, PIA_CTL_CMD
		LDY #SIO_DELAY_T0
		JSR SioDelay
		JSR SioSendStart
		LDY #0
:		LDA sioFrame,y
		JSR SioPutByte
		INY
		CPY #4
		BNE :-
		LDA sioChksum
		JSR SioPutByte
		JSR SioSendEnd
		JSR SioRecvStart		; be ready before the device can answer
		LDY #SIO_DELAY_T1
		JSR SioDelay
		LoadB PIA_PBCTL, PIA_CTL_IDLE

		LDX #DEV_NOT_FOUND		; no answer, no device
		LDA #SIO_TIMEOUT_ACK
		JSR SioGetByte
		BCS @end
		LDX #INV_TRACK			; NAK - command or sector rejected
		CMP #SIO_ACK
		BNE @end

		BIT sioDir
		BVS SioReadData			; read (or '?')
		BMI @write
		; no data frame: wait for complete
		LDX #WR_VER_ERR
		JMP @complete

		; write: send data frame
@write:		LDY #SIO_DELAY_T3
		JSR SioDelay
		JSR SioSendStart
		LDY #0
		JSR SioFirst
:		LDA (r4),y
		JSR SioPutByte
		INY
		CPY sioEnd
		BNE :-
		JSR SioNext
		BCC :-
		LDA sioChksum
		JSR SioPutByte
		JSR SioSendEnd
		JSR SioRecvStart
		LDX #WR_VER_ERR
		LDA #SIO_TIMEOUT_ACK		; data frame accepted?
		JSR SioGetByte
		BCS @end
		CMP #SIO_ACK
		BNE @end
@complete:	JSR SioGetCmpl			; done?
		BCS @end
		CMP #SIO_COMPLETE
		BNE @end
		LDX #0
@end:		RTS

SioReadData:	LDX #DAT_CHKSUM_ERR
		JSR SioGetCmpl			; complete or error, then data frame
		BCS @end
		STA sioStatus
		LDA #0
		STA sioChksum			; checksum covers only the data
		STA sioMismatch
		LDY #0
		JSR SioFirst
@loop:		LDA #SIO_TIMEOUT_BYTE
		JSR SioGetByte
		BCS @short
		BIT sioVerify
		BMI @verify
		STA (r4),y
		INY
		CPY sioEnd
		BNE @loop
		JSR SioNext
		BCC @loop
		BCS @chksum
@verify:	CMP (r4),y
		BEQ :+
		STX sioMismatch			; any nonzero value
:		INY
		CPY sioLen
		BNE @loop
@chksum:	MoveB sioChksum, sioStatus+1
		LDA #SIO_TIMEOUT_BYTE
		JSR SioGetByte
		BCS @end
		CMP sioStatus+1
		BNE @end
		LDA POKEY_SKSTAT		; framing error or overrun? (active low)
		AND #%11000000
		CMP #%11000000
		BNE @end
		LDA sioStatus
		CMP #SIO_COMPLETE
		BNE @end
		LDX #WR_VER_ERR
		LDA sioMismatch
		BNE @end
		LDX #0
@end:		RTS
; the device stopped early: for SioCall (not disk blocks) a shorter frame whose last byte is the checksum of
; the others is the answer (FujiNet's replies differ in size between firmware versions), sioLen is set to it
@short:		BIT sioAnyErr
		BMI @end
		LDA sioLeft			; (only in a long frame's first page)
		CMP sioPages
		BNE @end
		CPY #2
		BCC @end
		LoadB sioPages, 0
		DEY
		STY sioLen			; the data, less the checksum byte
		LDA #0				; checksum of the data
		LDY #0
:		CLC
		ADC (r4),y
		ADC #0
		INY
		CPY sioLen
		BNE :-
		CMP (r4),y
		BNE @end
		LDA sioStatus
		CMP #SIO_COMPLETE
		BNE @end
		LDX #0
		RTS

;---------------------------------------
; a data frame of sioPages full pages and sioLen bytes (0: 256) at (r4): sioEnd is where Y stops in its first page
SioFirst:	MoveB sioPages, sioLeft
		BNE :+
		MoveB sioLen, sioEnd
		RTS
:		LoadB sioEnd, 0
		RTS

; Y reached sioEnd: C=1 at the end of the frame, otherwise r4 is on the next page (Y is 0), C=0. A destroyed.
; r4 isn't put back: only SioCall's long frames move it, and SioCall keeps r4
SioNext:	SEC
		LDA sioLeft
		BEQ @rts
		INC r4+1
		DEC sioLeft
		BNE :+
		MoveB sioLen, sioEnd
:		CLC
@rts:		RTS

;---------------------------------------
; wait for complete/error byte, sioCmplRep times SIO_TIMEOUT_CMPL frames (a drive may seek and retry,
; FujiNet may wait for the network), returns C=1 on timeout, preserves X and Y
SioGetCmpl:	MoveB sioCmplRep, sioTicks2
:		LDA #SIO_TIMEOUT_CMPL
		JSR SioGetByte
		BCC :+
		DEC sioTicks2
		BNE :-
		SEC
:		RTS

;---------------------------------------
; restore POKEY and PIA state for keyboard scanning, preserves X
SioIdle:	LoadB POKEY_SKCTL, POKEY_SKCTL_KBD
		LoadB POKEY_IRQEN, POKEY_IRQ_KBD
		LoadB PIA_PBCTL, PIA_CTL_IDLE
		LDA #0
		STA POKEY_AUDC3
		STA POKEY_AUDC4
		STA POKEY_AUDCTL
		RTS

;---------------------------------------
; wait Y scanlines
SioDelay:	STA ANTIC_WSYNC
		DEY
		BNE SioDelay
		RTS

;---------------------------------------
; prepare POKEY for sending a frame, clear checksum
SioSendStart:	LDA #POKEY_SKCTL_TX
		STA POKEY_SKCTL
		STA POKEY_SKREST
		LDA #POKEY_IRQ_KBD
		STA POKEY_IRQEN
		LDA #POKEY_IRQ_KBD|POKEY_IRQ_SEROR|POKEY_IRQ_SEROC
		STA POKEY_IRQEN
		LDA #0
		STA sioChksum
		STA sioTxBusy
		RTS

;---------------------------------------
; send byte from A, add it to checksum, preserves X and Y
SioPutByte:	PHA
		CLC
		ADC sioChksum
		ADC #0
		STA sioChksum
		BIT sioTxBusy			; first byte goes straight to SEROUT
		BPL @put
:		LDA POKEY_IRQST			; wait until previous byte moves to shift register
		AND #POKEY_IRQ_SEROR
		BNE :-
		LDA #POKEY_IRQ_KBD|POKEY_IRQ_SEROC
		STA POKEY_IRQEN
		LDA #POKEY_IRQ_KBD|POKEY_IRQ_SEROR|POKEY_IRQ_SEROC
		STA POKEY_IRQEN
@put:		PLA
		STA POKEY_SEROUT
		LoadB sioTxBusy, $ff
		RTS

;---------------------------------------
; wait until the last byte is sent out
SioSendEnd:
:		LDA POKEY_IRQST			; last byte moved to shift register
		AND #POKEY_IRQ_SEROR
		BNE :-
:		LDA POKEY_IRQST			; and shifted out
		AND #POKEY_IRQ_SEROC
		BNE :-
		RTS

;---------------------------------------
; prepare POKEY for receiving bytes
SioRecvStart:	LDA #POKEY_SKCTL_RX
		STA POKEY_SKCTL
		STA POKEY_SKREST
		LDA #POKEY_IRQ_KBD
		STA POKEY_IRQEN
		LDA #POKEY_IRQ_KBD|POKEY_IRQ_SERIN
		STA POKEY_IRQEN
		RTS

;---------------------------------------
; receive byte into A, A on input is timeout in frames
; returns C=1 on timeout, adds byte to checksum, preserves X and Y
SioGetByte:	STA sioTicks
		LDA jiffyCounter
		STA sioJiffy
@wait:		LDA POKEY_IRQST
		AND #POKEY_IRQ_SERIN
		BEQ @got
		LDA jiffyCounter
		CMP sioJiffy
		BEQ @wait
		STA sioJiffy
		DEC sioTicks
		BNE @wait
		SEC
		RTS
@got:		LDA #POKEY_IRQ_KBD
		STA POKEY_IRQEN
		LDA #POKEY_IRQ_KBD|POKEY_IRQ_SERIN
		STA POKEY_IRQEN
		LDA POKEY_SERIN
		PHA
		CLC
		ADC sioChksum
		ADC #0
		STA sioChksum
		PLA
		CLC
		RTS
