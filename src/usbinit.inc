;=============================================================================
; usbinit.inc - USB transport of EUSBASPI.SYS (initialisation, discarded)
;
; Finds the USB host controllers on the PCI bus, takes the supported ones
; over from the BIOS, powers and resets the root ports, enumerates the
; devices and registers every LUN of a bulk-only mass storage device as an
; ASPI target.
;=============================================================================

; EAX = the address an XMS lock returned for a block of ECX bytes -> EAX =
; the physical address of its start, for a controller's DMA; CF if the block
; is not one physically contiguous range.  XMS 3.0 makes the lock's address a
; linear one: under a memory manager that pages (386MAX maps extended memory
; elsewhere, its first 64 KB above the HMA for one) only VDS knows where the
; memory is.  Without VDS there is no paging, so the address is physical.
xms_phys:
        cmp     byte [vds_ok], 0
        je      .ok
        push    es
        push    di
        push    dx
        mov     [dds_size], ecx
        mov     [dds_off], eax
        mov     word [dds_seg], 0
        mov     word [dds_bufid], 0
        push    cs
        pop     es
        mov     di, dds
        mov     dx, 000Ch               ; no buffer, no remap
        mov     ax, 8103h               ; lock DMA region (stays locked)
        int     4Bh
        jc      .out
        mov     eax, [dds_phys]
.out:   pop     dx
        pop     di
        pop     es
        ret
.ok:    clc
        ret

; next free DMA page (cleared, locked) -> AX = offset from ud_base,
; EDX = physical address; CF if the DMA area is used up
alloc_page:
        push    cx
        push    di
        mov     ax, [ud_next]
        mov     cx, [ud_base]
        sub     cx, dma_area
        add     cx, ax
        add     cx, 1000h
%ifdef STACK_IN_DMA
        cmp     cx, [dma_limit]
%else
        cmp     cx, DMA_RESERVE
%endif
        ja      .full
        add     word [ud_next], 1000h
        push    ax
        push    es
        push    cs
        pop     es
        mov     di, [ud_base]
        add     di, ax
        push    di
        mov     cx, 800h
        xor     ax, ax
        rep     stosw
        pop     ax
        pop     es
        mov     ecx, 1000h
        call    get_phys
        mov     edx, eax
        pop     ax
        jmp     .out
.full:  stc
.out:   pop     di
        pop     cx
        ret

; DMA area: 4 KB aligned, bounce page + structure page, each locked alone
usb_setup_dma:
        mov     ax, cs
        movzx   eax, ax
        shl     eax, 4
        add     eax, dma_area
        mov     edx, eax
        add     eax, 0FFFh              ; align to 4 KB
        and     ax, 0F000h
        sub     eax, edx
        add     ax, dma_area
        mov     [ud_base], ax
        mov     bx, ax
%ifdef STACK_IN_DMA
        ; the 4 KB of slack around the pages hold the stack: before them
        ; when 2 KB are there, else after the last page (the pages end
        ; 2 KB earlier; at the end of init the stack goes right after the
        ; last page in use)
        sub     ax, dma_area
        cmp     ax, STACK_SIZE
        jb      .stend
        mov     word [stack_ptr], dma_area + STACK_SIZE
        jmp     .st
.stend: mov     word [stack_ptr], dma_area + DMA_RESERVE
        mov     word [dma_limit], DMA_RESERVE - STACK_SIZE
.st:
%endif

        lea     di, [bx+UD_BOUNCE]      ; clear everything
        mov     cx, UD_USED / 2
        xor     ax, ax
        push    es
        push    cs
        pop     es
        rep     stosw
        pop     es

        lea     ax, [bx+UD_BOUNCE]
        mov     [bounce_ptr], ax
        mov     ecx, USB_BOUNCE
        call    get_phys
        jc      .fail
        mov     [phys_bounce], eax
        lea     ax, [bx+UD_HCCA]
        mov     ecx, UD_USED - UD_HCCA
        call    get_phys
        jc      .fail
        mov     [phys_ud], eax
        lea     ax, [bx+UD_SCRATCH]     ; INT 15h register access
        mov     [scratch_ptr], ax
        push    edx                     ; its linear address: INT 15h AH=87h
        mov     dx, cs                  ; of a memory manager moves in the
        movzx   edx, dx                 ; address space of DOS, and a UMB
        shl     edx, 4                  ; is not where VDS says it is
        movzx   eax, ax
        add     eax, edx
        pop     edx
        mov     [phys_scratch], eax

        mov     ax, cs                  ; flat mode GDT
        movzx   eax, ax
        shl     eax, 4
        add     eax, flat_gdt
        mov     [flat_gdtr+2], eax
        clc
.fail:  ret

;-----------------------------------------------------------------------------
; Find the USB host controllers (class 0C03h)
;-----------------------------------------------------------------------------
usb_scan:
        mov     ax, 0B101h
        xor     edi, edi
        int     1Ah
        jc      .out
        cmp     edx, 'PCI '
        jne     .out
        mov     [pci_lastbus], cl
        xor     bx, bx
.dev:   mov     [pci_bdf], bx
        xor     di, di
        call    pci_rd
        cmp     cx, 0FFFFh
        jne     .present
        test    bl, 7
        jnz     .next
        or      bl, 7
        jmp     .next
.present:
        mov     [pci_vendev], ecx
        mov     di, 08h
        call    pci_rd
        shr     ecx, 8
        mov     dl, cl                  ; prog-if
        shr     ecx, 8
        cmp     cx, 0C03h
        jne     .func0
        call    usb_found_hc
.func0: test    bl, 7
        jnz     .next
        mov     di, 0Ch
        call    pci_rd
        test    ecx, 00800000h
        jnz     .next
        or      bl, 7
.next:  inc     bl
        jnz     .dev
        cmp     bh, [pci_lastbus]
        jae     .init
        inc     bh
        jmp     .dev
.init:  ; An Intel xHCI that takes the EHCI's ports over comes first, so
        ; the devices on them are not enumerated on EHCI and then pulled away
        cmp     byte [xh_route_first], 0
        je      .ehci
        mov     al, HC_XHCI
        call    usb_init_type
.ehci:  ; EHCI first: it hands full and low speed devices to its companion
        ; controllers, which are enumerated afterwards
        mov     al, HC_EHCI
        call    usb_init_type
        mov     al, HC_OHCI
        call    usb_init_type
        mov     al, HC_UHCI
        call    usb_init_type
        cmp     byte [xh_route_first], 0
        jne     .out
        mov     al, HC_XHCI
        call    usb_init_type
.out:   ret

; initialise every recorded controller of type AL
usb_init_type:
        xor     bx, bx
.hc:    cmp     bl, [usb_hc_count]
        jae     .done
        cmp     [hc_type+bx], al
        jne     .next
        push    ax
        push    bx
        mov     al, bl
        cmp     byte [hc_type+bx], HC_EHCI
        je      .ehci
        cmp     byte [hc_type+bx], HC_UHCI
        je      .uhci
        cmp     byte [hc_type+bx], HC_XHCI
        je      .xhci
        call    ohci_init
        jmp     .ret
.uhci:  call    uhci_init
        jmp     .ret
.xhci:  call    xhci_init
        jmp     .ret
.ehci:  call    ehci_init
.ret:   pop     bx
        pop     ax
.next:  inc     bx
        jmp     .hc
.done:  ret

;-----------------------------------------------------------------------------
; usb_stop_all: stop and reset every controller and give its XMS back.  For
; the "not installed" exit: the schedules, the OHCI HCCA and the xHCI rings
; live in our segment, which DOS takes back, and a running OHCI writes its
; frame number into the HCCA every millisecond.
;-----------------------------------------------------------------------------
usb_stop_all:
        pushad
        mov     byte [ehci_rhc], 0FFh   ; (the EHCI schedules go off)
        xor     bx, bx
.hc:    cmp     bl, [usb_hc_count]
        jae     .xms
        push    bx
        mov     al, bl
        call    hc_select
        mov     al, [hc_type+bx]
        cmp     al, HC_OHCI
        je      .ohci
        cmp     al, HC_EHCI
        je      .ehci
        cmp     al, HC_UHCI
        je      .uhci
        cmp     al, HC_XHCI
        jne     .next

        cmp     word [xh_op], 0         ; xHCI: stop, wait for HCHalted,
        je      .next                   ; reset (not set up: leave it)
        mov     di, bx                  ; Intel: the ports back to EHCI
        add     di, di
        mov     ax, [hc_bdf+di]
        mov     [pci_bdf], ax
        mov     al, 0
        call    intel_route
        mov     ax, XO_USBCMD
        call    xop_rd
        and     al, ~1
        mov     ecx, eax
        mov     ax, XO_USBCMD
        call    xop_wr
        mov     ax, [xh_op]
        add     ax, XO_USBSTS
        mov     ecx, 1
        mov     edx, ecx
        mov     bx, 3
        call    wait_reg
        mov     ecx, 2
        mov     ax, XO_USBCMD
        call    xop_wr
        mov     ax, [xh_op]
        add     ax, XO_USBCMD
        mov     ecx, 2
        xor     edx, edx
        mov     bx, 19
        call    wait_reg
        jmp     .next

.ohci:  mov     ecx, OCS_HCR            ; OHCI: reset -> USBSUSPEND
        mov     ax, OHCI_CMDSTATUS
        call    reg_wr
        mov     ax, OHCI_CMDSTATUS
        mov     ecx, OCS_HCR
        xor     edx, edx
        mov     bx, 2
        call    wait_reg
        xor     ecx, ecx                ; and no HCCA
        mov     ax, OHCI_HCCA
        call    reg_wr
        jmp     .next

.ehci:  mov     ax, EHCI_USBCMD         ; EHCI: stop, ports back to the
        call    reg_rd                  ; companions, reset
        mov     ecx, eax
        and     ecx, ~(EC_RS | EC_ASE)
        mov     ax, EHCI_USBCMD
        call    reg_wr
        mov     ax, EHCI_USBSTS
        mov     ecx, ES_HALTED
        mov     edx, ecx
        mov     bx, 3
        call    wait_reg
        xor     ecx, ecx
        mov     ax, EHCI_CONFIGFLAG
        call    reg_wr
        mov     ecx, EC_HCRESET
        mov     ax, EHCI_USBCMD
        call    reg_wr
        mov     ax, EHCI_USBCMD
        mov     ecx, EC_HCRESET
        xor     edx, edx
        mov     bx, 5
        call    wait_reg
        jmp     .next

.uhci:  mov     dx, UHCI_USBCMD         ; UHCI: stop, reset, no frame list
        call    uhci_port_addr
        xor     ax, ax
        out     dx, ax
        mov     bx, 1
        call    delay_ticks
        mov     ax, UC_HCRESET
        out     dx, ax
        mov     bx, 1
        call    delay_ticks
        xor     ax, ax
        out     dx, ax
        mov     dx, UHCI_FRBASE
        call    uhci_port_addr
        xor     eax, eax
        out     dx, eax

.next:  pop     bx
        inc     bx
        jmp     .hc

.xms:   cmp     dword [xms_entry], 0
        je      .out
        mov     dx, [xh_xms]            ; xHCI scratchpad buffers
        call    .free
        mov     dx, [xh_ctx_xh]         ; xHCI device contexts
        call    .free
.out:   popad
        ret
.free:  or      dx, dx
        jz      .fret
        push    dx
        mov     ah, 0Dh                 ; unlock
        call    far [xms_entry]
        pop     dx
        mov     ah, 0Ah                 ; free
        call    far [xms_entry]
.fret:  ret

; USB controller at [pci_bdf], DL = prog-if
usb_found_hc:
        push    bx
        push    dx
        mov     al, HC_UHCI
        mov     si, msg_uhci
        cmp     dl, 00h
        je      .type
        mov     al, HC_OHCI
        mov     si, msg_ohci
        cmp     dl, 10h
        je      .type
        mov     al, HC_EHCI
        mov     si, msg_ehci
        cmp     dl, 20h
        je      .type
        mov     al, HC_XHCI
        mov     si, msg_xhci
        cmp     dl, 30h
        jne     .out
.type:  mov     [new_hc_type], al
        mov     [new_hc_name], si
        cmp     byte [opt_quiet], 0
        jne     .quiet
        call    print                   ; "OHCI"
        mov     si, msg_hc_at
        call    print
        mov     ax, [pci_vendev]
        call    print_hex16
        mov     al, ':'
        call    putc
        mov     ax, [pci_vendev+2]
        call    print_hex16
        mov     si, msg_ctl3            ; " at PCI "
        call    print
        mov     al, [pci_bdf+1]
        call    print_hex8
        mov     al, ':'
        call    putc
        mov     al, [pci_bdf]
        shr     al, 3
        call    print_hex8
        mov     al, '.'
        call    putc
        mov     al, [pci_bdf]
        and     al, 7
        add     al, '0'
        call    putc
.quiet: call    hc_quirks               ; chipset fixes, CF: not used
        jc      .unused
        cmp     byte [new_hc_type], HC_OHCI
        je      .ohci
        cmp     byte [new_hc_type], HC_EHCI
        je      .ohci
        cmp     byte [new_hc_type], HC_UHCI
        je      .uhci
        cmp     byte [new_hc_type], HC_XHCI
        jne     .later
        cmp     byte [opt_xhci], 0
        jne     .ohci
        cmp     byte [opt_quiet], 0
        jne     .out
        mov     si, msg_xhci_skip
        call    print
        jmp     .out
.later: cmp     byte [opt_quiet], 0
        jne     .out
        mov     si, msg_hc_later
        call    print
        jmp     .out

.uhci:  movzx   bx, byte [usb_hc_count]
        cmp     bx, USB_MAX_HC
        jae     .out
        mov     di, PCI_BAR0 + 16       ; BAR4: I/O ports
        call    pci_rd
        test    cl, 1
        jz      .bad
        and     ecx, 0FFE0h
        jz      .bad
        push    ecx
        mov     di, PCI_CMD             ; I/O decode + bus master on
        call    pci_rd
        or      cl, PCI_CMD_IO | PCI_CMD_MASTER
        call    pci_wr
        pop     ecx
        jmp     .store
.ohci:  movzx   bx, byte [usb_hc_count]
        cmp     bx, USB_MAX_HC
        jae     .out
        mov     di, PCI_BAR0
        call    pci_rd
        test    cl, 1                   ; must be a memory BAR
        jnz     .bad
        mov     al, cl
        and     ecx, 0FFFFFF00h
        jz      .bad
        and     al, 6                   ; 64 bit BAR above 4 GB?
        cmp     al, 4
        jne     .bar32
        push    ecx
        mov     di, PCI_BAR0 + 4
        call    pci_rd
        or      ecx, ecx
        pop     ecx
        jnz     .high
.bar32:
        push    ecx
        mov     di, PCI_CMD             ; memory decode + bus master on
        call    pci_rd
        or      cl, PCI_CMD_MEM | PCI_CMD_MASTER
        call    pci_wr
        pop     ecx
.store: mov     al, [new_hc_type]
        mov     [hc_type+bx], al
        cmp     al, HC_EHCI             ; the EHCI bulk ring: NEC uPD720101
        jne     .noring
%ifndef RINGALL                         ; (test builds: on every EHCI)
        cmp     dword [pci_vendev], 00E01033h
        jne     .noring
%endif
        mov     byte [hc_ring+bx], 1
.noring:
        mov     di, bx
        add     di, di
        mov     ax, [pci_bdf]
        mov     [hc_bdf+di], ax
        add     di, di
        mov     [hc_base+di], ecx
        inc     byte [usb_hc_count]
        cmp     byte [opt_quiet], 0
        jne     .init
        mov     si, msg_ctl4            ; ", ABAR "
        call    print
        mov     eax, ecx
        call    print_hex32
        mov     si, msg_crlf
        call    print
.init:  jmp     .out
.bad:   cmp     byte [opt_quiet], 0
        jne     .out
        mov     si, msg_bad_bar
        call    print
        jmp     .out
.high:  mov     si, msg_bar_high
        jmp     .why
.unused:
        mov     si, msg_hc_unused
.why:   cmp     byte [opt_quiet], 0
        jne     .out
        call    print
.out:   pop     dx
        pop     bx
        ret

new_hc_type     db      0
new_hc_name     dw      0
xh_route_first  db      0               ; an Intel xHCI that takes the EHCI ports

;-----------------------------------------------------------------------------
; hc_quirks: chipset fixes for the controller at [pci_bdf] ([pci_vendev],
; [new_hc_type]), applied before any controller is touched.  From Linux's
; drivers/usb/host/pci-quirks.c and ehci-pci.c.  CF = do not use it.
;-----------------------------------------------------------------------------
hc_quirks:
        mov     eax, [pci_vendev]
        cmp     byte [new_hc_type], HC_XHCI
        je      .xhci
        cmp     byte [new_hc_type], HC_EHCI
        jne     .ok
        cmp     eax, 74631022h          ; AMD-8111 EHCI: broken (erratum), its
        je      .unused                 ; OHCI companions keep the ports
        cmp     eax, 43861002h          ; ATI SB600 EHCI
        je      .sbx00
        cmp     eax, 43961002h          ; SB700 EHCI
        je      .sbx00
        cmp     eax, 31041106h          ; VIA VT6212
        jne     .ok
        mov     di, 08h                 ; revision 6xh only
        call    pci_rdb
        and     cl, 0F0h
        cmp     cl, 60h
        jne     .ok
        mov     di, 4Bh                 ; the 1 us EHCI sleep time hogs the
        call    pci_rdb                 ; PCI bus: bit 5 off it
        test    cl, 20h
        jnz     .ok
        or      cl, 20h
        call    pci_wrb
        jmp     .ok
.sbx00: ; SB600 and SB700 up to A12 (SMBus 00:14.0 revision 10h-1Fh,
        ; 3Ah-3Bh): devices stop answering unless async park is off
        push    word [pci_bdf]
        mov     word [pci_bdf], 14h << 3
        xor     di, di
        call    pci_rd
        mov     di, 08h
        push    ecx
        call    pci_rdb
        pop     eax
        pop     word [pci_bdf]
        cmp     eax, 43851002h
        jne     .ok
        mov     al, cl
        and     al, 0F0h
        cmp     al, 10h
        je      .park
        cmp     cl, 3Ah
        jb      .ok
        cmp     cl, 3Bh
        ja      .ok
.park:  mov     di, 53h
        call    pci_rdb
        or      cl, 08h
        call    pci_wrb
        jmp     .ok
.xhci:  cmp     byte [opt_xhci], 0
        je      .ok
        mov     ecx, eax
        call    intel_switchable
        jnc     .ok
        mov     byte [xh_route_first], 1
.ok:    clc
        ret
.unused:
        stc
        ret

; ECX = vendor/device: CF = Intel 7/8/9 series (and Bay Trail) xHCI that
; can take the USB 2 ports of the EHCI controllers
intel_switchable:
        push    si
        push    ax
        cmp     cx, 8086h
        jne     .no
        mov     si, intel_xswitch
.id:    lodsw
        or      ax, ax
        jz      .no
        push    ecx
        shr     ecx, 16
        cmp     ax, cx
        pop     ecx
        jne     .id
        stc
        jmp     .out
.no:    clc
.out:   pop     ax
        pop     si
        ret

intel_xswitch   dw      1E31h, 8C31h, 9C31h, 8CB1h, 9CB1h, 8D31h, 0F35h, 0

; route the switchable USB 2 and USB 3 ports of the Intel xHCI at [pci_bdf]
; to it (AL = 0FFh, after the BIOS handoff) or back to EHCI (AL = 0)
intel_route:
        push    ax
        xor     di, di
        call    pci_rd
        call    intel_switchable
        pop     ax
        jnc     .out
        xor     ecx, ecx
        or      al, al
        jz      .pssen
        mov     di, 0DCh                ; USB3PRM: the ports that can be enabled
        call    pci_rd
.pssen: mov     di, 0D8h                ; USB3_PSSEN: SuperSpeed on
        call    pci_wr
        or      al, al
        jz      .xusb2
        mov     di, 0D4h                ; XUSB2PRM: the ports that can be routed
        call    pci_rd
.xusb2: mov     di, 0D0h                ; XUSB2PR: USB 2 ports to xHCI
        call    pci_wr
        cmp     byte [opt_quiet], 0
        jne     .out
        or      al, al
        jz      .out
        mov     si, msg_xroute
        call    print
        mov     eax, ecx
        call    print_hex32
        mov     si, msg_crlf
        call    print
.out:   ret

; DI = register -> CL, CL = value -> DI (bytes)
pci_rdb:
        push    ax
        push    bx
        mov     bx, [pci_bdf]
        mov     ax, 0B108h
        int     1Ah
        pop     bx
        pop     ax
        ret
pci_wrb:
        push    ax
        push    bx
        mov     bx, [pci_bdf]
        mov     ax, 0B10Bh
        int     1Ah
        pop     bx
        pop     ax
        ret

;-----------------------------------------------------------------------------
; UHCI: switch off the BIOS legacy support, reset, frame list with one
; queue head in every frame, start, reset the two root ports.
; AL = controller index
;-----------------------------------------------------------------------------
uhci_init:
        mov     [init_hc], al
        mov     byte [cur_hc], 0FFh
        call    hc_select
        movzx   bx, al
        add     bx, bx
        mov     ax, [hc_bdf+bx]
        mov     [pci_bdf], ax
        mov     di, 0C0h                ; LEGSUP: no SMIs, clear status
        call    pci_rd
        mov     cx, 8F00h
        call    pci_wr

        mov     dx, UHCI_USBCMD         ; stop
        call    uhci_port_addr
        xor     ax, ax
        out     dx, ax
        cmp     byte [eh_handed], 0     ; after a handover no global reset
        jne     .hcr                    ; (as Linux): the bus reset loses
        mov     ax, UC_GRESET           ; the VIA companion's connect
        out     dx, ax
        mov     bx, 1
        call    delay_ticks
        xor     ax, ax
        out     dx, ax
        mov     bx, 1
        call    delay_ticks
.hcr:   mov     ax, UC_HCRESET
        out     dx, ax
        mov     cx, 20
.rst:   mov     bx, 1
        call    delay_ticks
        in      ax, dx
        test    al, UC_HCRESET
        jz      .reset
        loop    .rst
        jmp     .dead
.reset:
        ; two frame lists for all UHCI controllers: every frame -> our
        ; queue head (the controller with a transfer), nothing (the others)
        cmp     dword [phys_fl], 0
        jne     .lists
        call    alloc_page
        jc      .dead
        mov     si, ax
        mov     [phys_fl], edx
        call    alloc_page
        jc      .dead
        mov     [phys_fl_idle], edx
        push    ax
        mov     ax, UD_UQH
        call    ud_addr
        mov     dword [di], 1           ; no next QH
        mov     dword [di+4], 1         ; no TDs
        or      al, 2
        mov     ebx, eax
        mov     di, [ud_base]
        add     di, si
        mov     cx, 1024
.fl:    mov     [di], ebx
        add     di, 4
        loop    .fl
        pop     ax
        mov     di, [ud_base]
        add     di, ax
        mov     cx, 1024
.fli:   mov     dword [di], 1
        add     di, 4
        loop    .fli
.lists:

        mov     dx, UHCI_USBINTR
        call    uhci_port_addr
        xor     ax, ax
        out     dx, ax
        mov     dx, UHCI_FRNUM
        call    uhci_port_addr
        out     dx, ax
        mov     eax, [phys_fl_idle]
        call    uhci_set_fl
        mov     dx, UHCI_SOFMOD
        call    uhci_port_addr
        mov     al, 40h
        out     dx, al
        mov     dx, UHCI_USBSTS         ; clear status
        call    uhci_port_addr
        mov     ax, 3Fh
        out     dx, ax
        mov     dx, UHCI_USBCMD
        call    uhci_port_addr
        mov     ax, UC_RS | UC_CF | UC_MAXP
        out     dx, ax
        mov     bx, 1
        cmp     byte [eh_handed], 0     ; EHCI handed devices over: give
        je      .settle                 ; the ports time to see them
        mov     bx, 4
.settle:
        call    delay_ticks

        mov     cl, 2
        push    bx
        movzx   bx, byte [init_hc]
        mov     [hc_nports+bx], cl
        pop     bx
        xor     si, si                  ; two root ports
.port:  mov     [init_port], si
        push    si
        call    uhci_port
        pop     si
        inc     si
        cmp     si, 2
        jb      .port
        ret
.dead:  cmp     byte [opt_quiet], 0
        jne     .out
        mov     si, msg_hc_dead
        call    print
.out:   ret

uhci_port:
        mov     dx, [init_port]
        add     dx, dx
        add     dx, UHCI_PORTSC
        call    uhci_port_addr
        cmp     byte [eh_handed], 0     ; /V after a handover: the port
        je      .st                     ; status (devices the companion
        call    .stat                   ; did not find)
        test    al, UP_CCS
        jnz     .st
        test    al, 30h                 ; D+ or D- up: a device the VIA
        jz      .st                     ; companion does not report yet
        mov     ax, UP_CSC | UP_PEC     ; (CSC but no CCS): clear the
        out     dx, ax                  ; changes, wait <= 1 s, then
        mov     cx, 18                  ; reset and enable the port anyway
.wcc:   push    cx
        mov     bx, 1
        call    delay_ticks
        pop     cx
        in      ax, dx
        test    al, UP_CCS
        loopz   .wcc
        call    .stat
        jmp     .reset
.st:    in      ax, dx
        test    al, UP_CCS
        jz      .out
.reset: mov     ax, UP_PR               ; reset >= 50 ms
        out     dx, ax
        mov     bx, 1
        call    delay_ticks
        xor     ax, ax
        out     dx, ax
        mov     cx, 10                  ; enable, until it sticks
.en:    mov     ax, UP_PE | UP_CSC | UP_PEC     ; as Linux: whatever CCS
        out     dx, ax
        push    cx
        mov     bx, 1
        call    delay_ticks
        pop     cx
        in      ax, dx
        test    al, UP_PE
        jnz     .on
        loop    .en
.fail:  cmp     byte [opt_verbose], 0   ; /V: the status once more
        je      .out
        call    .stat
        call    uhci_port_msg
        mov     si, msg_no_enable
        jmp     print
.on:    xor     cl, cl                  ; full speed
        test    ax, UP_LSDA
        jz      .speed
        inc     cl                      ; low speed
.speed: mov     [init_speed], cl
        call    usb_enum_device
.out:   ret
; /V: "    port n: UHCI status xxxx"; AX = the status, keeps DX
.stat:  in      ax, dx
        cmp     byte [opt_verbose], 0
        je      .sret
        call    uhci_port_msg
        mov     si, msg_status
        call    print
        call    print_hex16
        mov     si, msg_crlf
        call    print
        in      ax, dx
.sret:  ret

; "    port n" (UHCI ports: the controller's own numbers 0 and 1); keeps AX, DX
uhci_port_msg:
        push    ax
        push    dx
        mov     si, msg_usbport
        call    print
        mov     ax, [init_port]
        call    print_dec
        pop     dx
        pop     ax
        ret

;-----------------------------------------------------------------------------
; xHCI: BIOS handoff, reset, scratchpads (XMS), rings, start, ports.
; AL = controller index
;-----------------------------------------------------------------------------
xhci_init:
        mov     [init_hc], al
        cmp     byte [xh_nhc], XHCI_MAX
        jb      .first
        mov     si, msg_xhci_one
        cmp     byte [opt_quiet], 0
        je      .msg
        ret
.first: mov     byte [cur_hc], 0FFh
        call    hc_select               ; its (empty) state
        cmp     dword [xh_phys], 0      ; the shared page, once
        jne     .area
        xor     bx, bx
        call    xh_getpage
        jc      .dead
        call    xh_ctx_xms
.area:  mov     al, [xh_nhc]
        mov     ah, 0
        mov     dx, XH_AREA_SIZE
        mul     dx
        add     ax, XH_AREA0
        mov     [xh_area], ax
        inc     byte [xh_nhc]
        mov     word [xh_cmd_st], 0100h
        mov     byte [xh_evt_deq], 0
        mov     byte [xh_evt_cyc], 1

        xor     ax, ax                  ; capability registers
        call    reg_rd
        movzx   ax, al
        mov     [xh_op], ax
        mov     ax, 4
        call    reg_rd
        mov     [xh_hcs1], eax
        mov     ax, 8
        call    reg_rd
        mov     [xh_hcs2], eax
        mov     ax, 10h
        call    reg_rd
        mov     [xh_hcc], eax
        mov     ax, 14h
        call    reg_rd
        and     ax, ~3
        mov     [xh_db], ax
        mov     ax, 18h
        call    reg_rd
        and     ax, ~1Fh
        mov     [xh_rt], ax
        mov     byte [xh_csh], 5
        test    byte [xh_hcc], 4        ; 64 byte contexts
        jz      .ecp
        mov     byte [xh_csh], 6

.ecp:   ; BIOS handoff: USB legacy support capability
        mov     ax, [xh_hcc+2]
        shl     ax, 2
.cap:   or      ax, ax
        jz      .reset
        mov     [xh_capoff], ax
        call    reg_rd
        cmp     al, 1
        je      .legacy
        movzx   dx, ah
        or      dx, dx
        jz      .reset
        shl     dx, 2
        mov     ax, [xh_capoff]
        add     ax, dx
        jmp     .cap
.legacy:
        test    eax, 1 << 16            ; BIOS owned?
        jz      .smi
        mov     ecx, eax
        or      ecx, 1 << 24            ; OS owned
        mov     ax, [xh_capoff]
        call    reg_wr
        mov     cx, 19
.own:   push    cx
        mov     bx, 1
        call    delay_ticks
        mov     ax, [xh_capoff]
        call    reg_rd
        pop     cx
        test    eax, 1 << 16
        jz      .smi
        loop    .own
        mov     ecx, eax                ; the BIOS does not let go: take it
        and     ecx, ~(1 << 16)
        or      ecx, 1 << 24
        mov     ax, [xh_capoff]
        call    reg_wr
.smi:   mov     ax, [xh_capoff]         ; no SMIs, clear their status
        add     ax, 4
        call    reg_rd
        and     eax, 000E1FEEh
        or      eax, 0E0000000h
        mov     ecx, eax
        mov     ax, [xh_capoff]
        add     ax, 4
        call    reg_wr

.reset: movzx   di, byte [init_hc]      ; Intel: the EHCI ports to xHCI
        add     di, di
        push    word [pci_bdf]
        mov     ax, [hc_bdf+di]
        mov     [pci_bdf], ax
        mov     al, 0FFh
        call    intel_route
        pop     word [pci_bdf]
        mov     ax, XO_USBCMD           ; stop, reset
        call    xop_rd
        and     al, ~1
        mov     ecx, eax
        mov     ax, XO_USBCMD
        call    xop_wr
        mov     ax, [xh_op]
        add     ax, XO_USBSTS
        mov     ecx, 1
        mov     edx, ecx
        mov     bx, 3
        call    wait_reg
        mov     ecx, 2
        mov     ax, XO_USBCMD
        call    xop_wr
        mov     bx, 1
        call    delay_ticks
        mov     ax, [xh_op]
        add     ax, XO_USBCMD
        mov     ecx, 2
        xor     edx, edx
        mov     bx, 19
        call    wait_reg
        jc      .dead
        mov     ax, [xh_op]             ; controller not ready
        add     ax, XO_USBSTS
        mov     ecx, 800h
        xor     edx, edx
        mov     bx, 19
        call    wait_reg
        jc      .dead

        movzx   ecx, byte [xh_hcs1]     ; device slots
        cmp     cl, XHCI_SLOTS
        jbe     .slots
        mov     cl, XHCI_SLOTS
.slots: mov     ax, XO_CONFIG
        call    xop_wr
        call    xh_scratchpad
        jnc     .dcbaa
        mov     si, msg_xhci_scr
        jmp     .msg
.dcbaa: mov     ax, XH_DCBAA            ; entry 0: the scratchpad array
        add     ax, [xh_area]
        call    xa
        mov     ecx, eax
        mov     eax, [xh_scr_arr]
        mov     [di], eax
        mov     ax, XO_DCBAAP
        call    xop_wr
        xor     ecx, ecx
        mov     ax, XO_DCBAAP + 4
        call    xop_wr

        mov     ax, XH_CMDR             ; command ring, cycle 1
        add     ax, [xh_area]
        call    xa
        mov     ecx, eax
        or      cl, 1
        mov     ax, XO_CRCR
        call    xop_wr
        xor     ecx, ecx
        mov     ax, XO_CRCR + 4
        call    xop_wr

        mov     ax, XH_EVTR             ; event ring: one segment
        add     ax, [xh_area]
        call    xa
        mov     edx, eax
        mov     ax, XH_ERST
        add     ax, [xh_area]
        call    xa
        mov     [di], edx
        mov     dword [di+4], 0
        mov     dword [di+8], XH_EVT_TRBS
        mov     dword [di+12], 0
        mov     ecx, 1
        mov     ax, XR_ERSTSZ
        call    xrt_wr
        mov     ecx, edx
        mov     ax, XR_ERDP
        call    xrt_wr
        xor     ecx, ecx
        mov     ax, XR_ERDP + 4
        call    xrt_wr
        mov     ax, XH_ERST
        add     ax, [xh_area]
        call    xa
        mov     ecx, eax
        mov     ax, XR_ERSTBA
        call    xrt_wr
        xor     ecx, ecx
        mov     ax, XR_ERSTBA + 4
        call    xrt_wr
        mov     ecx, 1                  ; no interrupts, clear pending
        mov     ax, XR_IMAN
        call    xrt_wr

        mov     ecx, 1                  ; run
        mov     ax, XO_USBCMD
        call    xop_wr
        mov     ax, [xh_op]
        add     ax, XO_USBSTS
        mov     ecx, 1
        xor     edx, edx
        mov     bx, 3
        call    wait_reg
        jc      .dead

        ; power all ports, give the links time to come up
        movzx   cx, byte [xh_hcs1+3]
        mov     [xh_ports], cx
        push    bx
        movzx   bx, byte [init_hc]
        mov     [hc_nports+bx], cl
        pop     bx
        xor     si, si
.pp:    cmp     si, [xh_ports]
        jae     .ppw
        call    xh_portreg
        call    reg_rd
        test    ax, 200h
        jnz     .ppn
        and     eax, XP_KEEP
        or      ax, 200h
        mov     ecx, eax
        mov     ax, [port_reg]
        call    reg_wr
.ppn:   inc     si
        jmp     .pp
.ppw:   mov     bx, 6
        call    delay_ticks
        xor     si, si
.port:  cmp     si, [xh_ports]
        jae     .done
        mov     [init_port], si
        push    si
        call    xhci_port
        pop     si
        inc     si
        jmp     .port
.done:  ret
.dead:  movzx   di, byte [init_hc]      ; Intel: EHCI keeps its ports
        add     di, di
        mov     ax, [hc_bdf+di]
        mov     [pci_bdf], ax
        mov     al, 0
        call    intel_route
        mov     si, msg_hc_dead
.msg:   cmp     byte [opt_quiet], 0
        jne     .done
        jmp     print

; port SI -> AX = [port_reg] = its PORTSC
xh_portreg:
        mov     ax, si
        shl     ax, 4
        add     ax, XO_PORTSC
        add     ax, [xh_op]
        mov     [port_reg], ax
        ret

xhci_port:
        mov     si, [init_port]
        call    xh_portreg
        call    reg_rd
        test    al, 1                   ; connected?
        jz      .out
        ; a port reset right before the device is addressed, on USB 3
        ; ports too, which enable themselves: so only this device is in
        ; the default state.  VirtualBox otherwise addresses the device of
        ; another USB 3 port: with two, the first did not answer.
        mov     byte [xh_warm], 0
        and     eax, XP_KEEP            ; port reset (a stuck USB 3 link
        or      al, 10h                 ; gets a warm reset below)
.reset: mov     ecx, eax
        mov     ax, [port_reg]
        call    reg_wr
        mov     ax, [port_reg]
        mov     ecx, (1 << 21) | (1 << 19) ; reset done (or warm reset done)
        xor     edx, edx
        mov     bx, 19
        call    xh_wait_any
        jc      .warm
        mov     bx, 1
        call    delay_ticks
        mov     ax, [port_reg]
        call    reg_rd
        test    al, 2
        jnz     .enabled
.warm:  ; a USB 3 link that is not in U0 needs a warm reset (80..120 ms)
        cmp     byte [xh_warm], 0
        jne     .out
        inc     byte [xh_warm]
        mov     ax, [port_reg]
        call    reg_rd
        test    al, 1
        jz      .out
        and     eax, XP_KEEP
        or      eax, XP_CHANGES | (1 << 31)
        jmp     .reset
.enabled:
        mov     ax, [port_reg]          ; clear the change bits
        call    reg_rd
        and     eax, XP_KEEP
        or      eax, XP_CHANGES
        mov     ecx, eax
        mov     ax, [port_reg]
        call    reg_wr
        mov     bx, 1
        call    delay_ticks
        mov     ax, [port_reg]
        call    reg_rd
        test    al, 2
        jz      .out
        shr     eax, 10                 ; port speed
        and     al, 0Fh
        mov     [xh_psi], al
        mov     cl, 3                   ; super speed
        cmp     al, 4
        jae     .speed
        mov     cl, 2
        cmp     al, 3
        je      .speed
        mov     cl, 1
        cmp     al, 2
        je      .speed
        mov     cl, 0
.speed: mov     [init_speed], cl
        call    usb_enum_device
.out:   ret

; wait until any bit of ECX is set in register AX (BX ticks); CF on timeout
xh_wait_any:
        push    eax
        push    esi
        push    di
        mov     di, ax
        pushf
        sti
        call    get_ticks
        mov     esi, eax
.p:     call    poll_pause
        mov     ax, di
        call    reg_rd
        test    eax, ecx
        jnz     .ok
        call    get_ticks
        sub     eax, esi
        cmp     ax, bx
        jbe     .p
        popf
        stc
        jmp     .out
.ok:    popf
        clc
.out:   pop     di
        pop     esi
        pop     eax
        ret

xh_warm         db      0

; scratchpad buffers the controller asks for, from XMS -> xh_scr_arr
; (0 if none are needed); CF if there is no memory for them
xh_scratchpad:
        mov     dword [xh_scr_arr], 0
        mov     eax, [xh_hcs2]
        mov     edx, eax
        shr     eax, 27
        and     ax, 1Fh
        shr     edx, 21
        and     dx, 1Fh
        shl     dx, 5
        or      ax, dx
%ifdef FORCE_SCR
        mov     ax, FORCE_SCR           ; tests: QEMU's xHCI asks for none
%endif
        mov     [xh_nscr], ax
        or      ax, ax
        jz      .ok
        cmp     dword [xms_entry], 0
        je      .fail
        mov     dx, ax                  ; array page, buffers, alignment
        add     dx, 2
        shl     dx, 2
        mov     ah, 09h
        call    far [xms_entry]
        or      ax, ax
        jz      .fail
        mov     [xh_xms], dx
        mov     ah, 0Ch                 ; lock: DX:BX = linear address
        call    far [xms_entry]
        or      ax, ax
        jz      .fail
        mov     ax, dx
        shl     eax, 16
        mov     ax, bx
        mov     edx, eax                ; its first whole page: the array
        add     eax, 0FFFh
        and     eax, ~0FFFh
        push    eax
        sub     eax, edx
        mov     [xms_mv_dst], eax
        pop     eax
        push    eax                     ; each page on its own: Jemm's VDS
        call    xh_page_phys            ;   finds no two pages of an XMS
        jc      .failp                  ;   block contiguous
        mov     [xh_scr_arr], eax
        pop     eax
        mov     di, [bounce_ptr]        ; the array in the bounce buffer
        mov     cx, [xh_nscr]
.e:     add     eax, 1000h
        push    eax
        call    xh_page_phys
        jc      .failp
        mov     [di], eax
        mov     dword [di+4], 0
        pop     eax
        add     di, 8
        loop    .e
        movzx   eax, word [xh_nscr]     ; copy it into the XMS block
        shl     eax, 3
        mov     [xms_mv_len], eax
        mov     ax, [bounce_ptr]
        mov     [xms_mv_src], ax
        mov     [xms_mv_src+2], cs
        mov     ax, [xh_xms]
        mov     [xms_mv_dh], ax
        mov     si, xms_move
        mov     ah, 0Bh
        call    far [xms_entry]
        or      ax, ax
        jz      .fail
.ok:    clc
        ret
.failp: pop     eax
.fail:  stc
        ret

; EAX = linear address of a 4 KB page of a locked XMS block -> its physical one
xh_page_phys:
        push    ecx
        mov     ecx, 1000h
        call    xms_phys
        pop     ecx
        ret

; is device BX on an xHCI controller?  ZF set if so
is_xhci:
        push    bx
        movzx   bx, byte [usbd_hc+bx]
        cmp     byte [hc_type+bx], HC_XHCI
        pop     bx
        ret

; input context entry CL -> DI, EAX = physical (entry cleared)
xh_inentry:
        push    cx
        movzx   ax, cl
        mov     cl, [xh_csh]
        shl     ax, cl
        add     ax, XH_INCTX
        call    xa
        pop     cx
        ret

; clear the input context and fill its slot context: CL = context entries
xh_inslot:
        push    cx
        mov     ax, XH_INCTX
        call    xa
        push    es
        push    cs
        pop     es
        push    di
        mov     cx, 440h / 2
        xor     ax, ax
        rep     stosw
        pop     di
        pop     es
        pop     cx
        mov     cl, 1                   ; entry 1: slot context
        push    cx
        call    xh_inentry
        pop     cx
        movzx   eax, byte [xh_dpsi+si]
        shl     eax, 20
        movzx   edx, ch
        shl     edx, 27
        or      eax, edx
        push    si
        shl     si, 2
        or      eax, [xh_droute+si]
        pop     si
        mov     [di], eax
        movzx   eax, byte [xh_dport+si]
        inc     ax
        shl     eax, 16
        mov     [di+4], eax
        push    si
        add     si, si
        movzx   eax, word [xh_dtt+si]   ; TT hub slot and port
        pop     si
        mov     [di+8], eax
        ret

; ring N (CX): clear it, reset its state -> EAX = physical address | DCS
xh_newring:
        push    di
        push    cx
        mov     di, cx
        add     di, di
        mov     word [xh_ring_st+di], 0100h
        mov     ax, cx
        call    xh_ringoff
        call    xa
        push    eax
        push    es
        push    cs
        pop     es
        mov     cx, 40h
        xor     ax, ax
        rep     stosw
        pop     es
        pop     eax
        or      al, 1
        pop     cx
        pop     di
        ret

; endpoint context for DCI DL: type DH, max packet AX, ring N CX
xh_inep:
        push    eax
        push    cx
        mov     cl, dl
        inc     cl
        call    xh_inentry
        pop     cx
        pop     eax
        movzx   eax, ax
        shl     eax, 16
        movzx   edx, dh
        shl     edx, 3
        or      eax, edx
        or      al, 3 << 1              ; 3 retries
        mov     [di+4], eax
        call    xh_newring
        mov     [di+8], eax
        mov     dword [di+12], 0
        mov     dword [di+16], 8
        ret

; command type EAX for the slot of xHCI device SI -> AL = completion code
xh_slotcmd:
        movzx   edx, byte [xh_slot+si]
        shl     edx, 24
        or      eax, edx
        mov     [xh_trb+12], eax
        jmp     xh_command

; xHCI page BX (number) taken from the DMA area if it has none yet; CF if
; the DMA area is used up
xh_getpage:
        push    bx
        shl     bx, 2
        cmp     dword [xh_phys+bx], 0   ; (CF clear)
        jne     .out
        push    ax
        push    edx
        call    alloc_page
        jc      .no
        mov     [xh_phys+bx], edx
        shr     bx, 1
        mov     [xh_poff+bx], ax
        clc
.no:    pop     edx
        pop     ax
.out:   pop     bx
        ret

; the device contexts of all xHCI devices in one XMS block (xh_ctx_phys),
; 4 KB aligned; without XMS they take DMA pages, four per page
xh_ctx_xms:
        pushad
        cmp     dword [xms_entry], 0
        je      .out
        mov     dx, (XHCI_DEV * XH_CTX_SIZE + 1000h) / 1024
        mov     ah, 09h
        call    far [xms_entry]
        or      ax, ax
        jz      .out
        mov     [xh_ctx_xh], dx
        mov     ah, 0Ch                 ; lock: DX:BX = linear address
        call    far [xms_entry]
        or      ax, ax
        jz      .free
        mov     ax, dx
        shl     eax, 16
        mov     ax, bx
        mov     ecx, XHCI_DEV * XH_CTX_SIZE + 1000h
        call    xms_phys
        jc      .unlock
        mov     edx, eax
        add     eax, 0FFFh
        and     eax, ~0FFFh
        mov     [xh_ctx_phys], eax
        sub     eax, edx
        mov     [xh_ctx_off], eax
        jmp     .out
.unlock:
        mov     dx, [xh_ctx_xh]
        mov     ah, 0Dh
        call    far [xms_entry]
.free:  mov     dx, [xh_ctx_xh]
        mov     ah, 0Ah
        call    far [xms_entry]
        mov     word [xh_ctx_xh], 0
.out:   popad
        ret

; xHCI device SI: its ring page, its device context cleared -> EDX = its
; physical address; CF if there is no memory for it
xh_devmem:
        push    ax
        push    bx
        push    cx
        push    di
        mov     bx, si                  ; the page of its rings
        shr     bx, 3
        inc     bx
        call    xh_getpage
        jc      .out
        mov     di, [bounce_ptr]        ; a cleared context
        mov     eax, [xh_ctx_phys]
        or      eax, eax
        jnz     .clear
        mov     bx, si                  ; without XMS: in a DMA page
        shr     bx, 2
        add     bx, XH_CTX_PAGE
        call    xh_getpage
        jc      .out
        shl     bx, 12
        mov     ax, si
        and     ax, 3
        shl     ax, 10
        add     ax, bx
        call    xa
.clear: push    eax
        push    es
        push    cs
        pop     es
        push    di
        mov     cx, XH_CTX_SIZE / 2
        xor     ax, ax
        rep     stosw
        pop     di
        pop     es
        pop     edx
        cmp     dword [xh_ctx_phys], 0
        je      .ok
        movzx   eax, si                 ; XMS: copy the cleared one there
        shl     eax, 10
        add     edx, eax
        add     eax, [xh_ctx_off]
        mov     [xms_mv_dst], eax
        mov     ax, [xh_ctx_xh]
        mov     [xms_mv_dh], ax
        mov     dword [xms_mv_len], XH_CTX_SIZE
        mov     [xms_mv_src], di
        mov     [xms_mv_src+2], cs
        push    si
        push    edx
        mov     si, xms_move
        mov     ah, 0Bh
        call    far [xms_entry]
        pop     edx
        pop     si
        cmp     ax, 1
        jne     .fail
.ok:    clc
        jmp     .out
.fail:  stc
.out:   pop     di
        pop     cx
        pop     bx
        pop     ax
        ret

; new device BX on [init_port] of the xHCI: Enable Slot, Address Device
xhci_new_dev:
        push    bx
        xor     si, si                  ; first free xHCI device
.free:  cmp     si, XHCI_DEV
        jae     .fail
        cmp     byte [xh_slot+si], 0
        je      .got
        inc     si
        jmp     .free
.got:
        mov     ax, si
        mov     [xh_map+bx], al
        call    xh_devmem               ; its rings, cleared device context
        jc      .fail
        mov     [xh_ctxp], edx
        mov     al, [usbd_rootport+bx]
        mov     [xh_dport+si], al
        mov     al, [usbd_speed+bx]     ; port speed id: 1 full, 2 low,
        inc     al                      ; 3 high, 4 super
        mov     [xh_dpsi+si], al
        mov     [xh_psi], al
        push    si
        push    bx
        shl     bx, 2
        mov     eax, [usbd_route+bx]
        shl     si, 2
        mov     [xh_droute+si], eax
        pop     bx
        pop     si
        mov     al, [usbd_tthub+bx]
        mov     ah, [usbd_ttport+bx]
        push    si
        add     si, si
        mov     [xh_dtt+si], ax
        pop     si
        call    xh_clr_trb
        mov     dword [xh_trb+12], XT_ENABLE_SLOT
        call    xh_command
        cmp     al, XC_SUCCESS
        jne     .fail
        mov     al, [xh_ev+15]
        mov     [xh_slot+si], al
        inc     byte [xh_count]

        mov     edx, [xh_ctxp]          ; DCBAA entry: its device context
        movzx   ax, byte [xh_slot+si]
        shl     ax, 3
        add     ax, XH_DCBAA
        add     ax, [xh_area]
        call    xa
        mov     [di], edx
        mov     dword [di+4], 0

        mov     ch, 1                   ; slot + EP0
        call    xh_inslot
        mov     ax, XH_INCTX
        call    xa
        mov     dword [di+4], 3         ; add slot and EP0
        mov     ax, 8                   ; EP0 max packet until we know
        cmp     byte [xh_psi], 3
        jb      .mps
        mov     ax, 64
        je      .mps
        mov     ax, 512
.mps:   mov     [xh_mps0], ax
        mov     dl, 1
        mov     dh, 4                   ; control
        mov     cx, si
        shl     cx, 2
        call    xh_inep
        call    xh_clr_trb
        mov     ax, XH_INCTX
        call    xa
        mov     [xh_trb], eax
        mov     eax, XT_ADDRESS_DEV
        call    xh_slotcmd
        cmp     al, XC_SUCCESS
        jne     .fail
        mov     bx, 1                   ; SET_ADDRESS recovery
        push    bx
        call    delay_ticks
        pop     bx
        pop     bx
        clc
        ret
.fail:  pop     bx
        stc
        ret

; EP0 max packet size of device BX (from the descriptor in usbd_mps0)
xhci_set_mps0:
        mov     si, bx
        add     si, si
        mov     ax, [usbd_mps0+si]
        cmp     byte [xh_psi], 4        ; super speed: 2^n
        jb      .ls
        mov     cl, al
        mov     ax, 1
        shl     ax, cl
        mov     [usbd_mps0+si], ax
        clc
        ret
.ls:    cmp     ax, [xh_mps0]
        je      .ok
        movzx   si, byte [xh_map+bx]    ; Evaluate Context with the new size
        push    ax
        mov     ch, 1
        call    xh_inslot
        mov     ax, XH_INCTX
        call    xa
        mov     dword [di+4], 2         ; EP0 only
        pop     ax
        push    ax                      ; EP0 context: only the max packet
        mov     cl, 2                   ; size is evaluated, the ring stays
        call    xh_inentry
        pop     ax
        movzx   eax, ax
        shl     eax, 16
        or      eax, (4 << 3) | (3 << 1)
        mov     [di+4], eax
        call    xh_clr_trb
        mov     ax, XH_INCTX
        call    xa
        mov     [xh_trb], eax
        mov     eax, XT_EVAL_CTX
        call    xh_slotcmd
        cmp     al, XC_SUCCESS
        jne     .bad
.ok:    clc
        ret
.bad:   stc
        ret

; bulk endpoints of device BX: Configure Endpoint
xhci_config_eps:
        movzx   si, byte [xh_map+bx]
        mov     al, [usbd_epin+bx]
        and     al, 0Fh
        shl     al, 1
        inc     al
        mov     [xh_dci_in], al
        mov     al, [usbd_epout+bx]
        and     al, 0Fh
        shl     al, 1
        mov     [xh_dci_out], al
        mov     ch, [xh_dci_in]         ; context entries: the highest DCI
        cmp     ch, al
        ja      .ce
        mov     ch, al
.ce:    mov     al, [usbd_epint+bx]
        shl     al, 1
        inc     al
        cmp     byte [usbd_epint+bx], 0
        je      .ce2
        cmp     ch, al
        ja      .ce2
        mov     ch, al
.ce2:   mov     al, 15                  ; room in our contexts
        cmp     byte [xh_csh], 6
        je      .room
        mov     al, 31
.room:  cmp     ch, al
        ja      .bad
        push    bx
        call    xh_inslot
        mov     ax, XH_INCTX
        call    xa
        mov     cl, [xh_dci_in]
        mov     edx, 1
        shl     edx, cl
        mov     cl, [xh_dci_out]
        mov     eax, 1
        shl     eax, cl
        or      eax, edx
        or      al, 1                   ; and the slot context
        mov     cl, [usbd_epint+bx]
        or      cl, cl
        jz      .addf
        shl     cl, 1
        inc     cl
        mov     edx, 1
        shl     edx, cl
        or      eax, edx
.addf:  mov     [di+4], eax
        pop     bx
        push    bx
        mov     di, bx
        add     di, di
        mov     ax, [usbd_mpsout+di]
        mov     dl, [xh_dci_out]
        mov     dh, 2                   ; bulk out
        mov     cx, si
        shl     cx, 2
        inc     cx
        call    xh_inep
        mov     dword [di+16], 1024     ; average TRB length
        pop     bx
        push    bx
        mov     di, bx
        add     di, di
        mov     ax, [usbd_mpsin+di]
        mov     dl, [xh_dci_in]
        mov     dh, 6                   ; bulk in
        mov     cx, si
        shl     cx, 2
        add     cx, 2
        call    xh_inep
        mov     dword [di+16], 1024
        pop     bx
        push    bx
        mov     al, [usbd_epint+bx]     ; CBI: interrupt IN
        or      al, al
        jz      .noint
        shl     al, 1
        inc     al
        mov     dl, al
        mov     di, bx
        add     di, di
        mov     ax, [usbd_mpsint+di]
        mov     dh, 7
        mov     cx, si
        shl     cx, 2
        add     cx, 3
        call    xh_inep
        mov     dword [di], 3 << 16     ; interval 1 ms
        mov     eax, [di+4]             ; max payload per interval: one packet
        and     eax, 0FFFF0000h
        or      al, 2                   ; average TRB length
        mov     [di+16], eax
.noint: call    xh_clr_trb
        mov     ax, XH_INCTX
        call    xa
        mov     [xh_trb], eax
        mov     eax, XT_CONFIG_EP
        call    xh_slotcmd
        pop     bx
        cmp     al, XC_SUCCESS
        jne     .bad
        clc
        ret
.bad:   stc
        ret

; give up device BX (on xHCI): Disable Slot
xhci_drop_dev:
        call    is_xhci
        jne     .out
        movzx   si, byte [xh_map+bx]
        cmp     si, XHCI_DEV
        jae     .out
        cmp     byte [xh_slot+si], 0
        je      .out
        push    bx
        call    xh_clr_trb
        mov     eax, XT_DISABLE_SLOT
        call    xh_slotcmd
        movzx   ax, byte [xh_slot+si]
        shl     ax, 3
        add     ax, XH_DCBAA
        add     ax, [xh_area]
        call    xa
        mov     dword [di], 0
        mov     byte [xh_slot+si], 0
        dec     byte [xh_count]
        pop     bx
        mov     byte [xh_map+bx], 0FFh
.out:   ret

; Hub BX (just configured): power its ports, reset them one by one and
; enumerate what is behind them.  Its number of ports goes to usbd_maxlun
; (/H looks at them, hotplug.inc).
usb_hub_scan:
        mov     byte [usbd_maxlun+bx], 0
        cmp     byte [usbd_tier+bx], 4  ; at most 5 tiers of hubs
        ja      .out
        mov     dx, 2900h               ; hub descriptor
        mov     si, 9
        cmp     byte [usbd_speed+bx], 3
        jb      .desc
        mov     ax, 0C20h               ; super speed hub: SET_HUB_DEPTH
        movzx   dx, byte [usbd_tier+bx] ;   (its tier: 0 on a root port)
        xor     cx, cx
        xor     si, si
        call    usb_control
        mov     dx, 2A00h               ; and its own hub descriptor
        mov     si, 12
.desc:  mov     ax, 06A0h
        xor     cx, cx
        call    usb_control
        cmp     al, US_OK
        jne     .hdfail
        mov     si, [bounce_ptr]
        mov     al, [si+2]
        cmp     al, 15
        jbe     .np
        mov     al, 15
.np:    mov     [hub_ports], al
        mov     [usbd_maxlun+bx], al
        mov     al, [si+3]              ; TT think time
        shr     al, 5
        and     al, 3
        mov     [hub_ttt], al
        call    is_xhci                 ; xHCI: high and super speed hubs
        jne     .power                  ; are described in the slot (ports,
        cmp     byte [usbd_speed+bx], 2 ; TT of a high speed one)
        jb      .power
        call    xhci_hub_slot
.power: mov     cl, 1                   ; power on all ports
.pw:    cmp     cl, [hub_ports]
        ja      .pwdone
        push    cx
        movzx   cx, cl
        mov     ax, 0323h               ; SET_FEATURE(PORT_POWER)
        mov     dx, 8
        xor     si, si
        call    usb_control
        pop     cx
        inc     cl
        jmp     .pw
.pwdone:
        push    bx
        mov     bx, 3                   ; power good, devices settle
        call    delay_ticks
        pop     bx
        mov     cl, 1
.port:  cmp     cl, [hub_ports]
        ja      .out
        push    cx
        call    hub_port
        pop     cx
        inc     cl
        jmp     .port
.hdfail:
        mov     byte [enum_step], 12
        mov     [enum_st], al
        jmp     print_fail
.out:   ret

; port CL of hub BX: reset, enumerate the device behind it
hub_port:
        movzx   cx, cl
        mov     [hub_cur], cx
        call    hub_status
        jc      .out
        test    al, 1                   ; connected?
        jz      .out
        mov     byte [enum_mode], 0
.again: call    hub_reset
        jc      .out
        mov     dl, 3                   ; a super speed hub's ports: super
        cmp     [usbd_speed+bx], dl     ;   speed (USB 2 devices are on its
        je      .spd                    ;   USB 2 half, a high speed hub)
        mov     dl, 0                   ; full speed
        test    ah, 2
        jz      .nls
        mov     dl, 1                   ; low speed
.nls:   test    ah, 4
        jz      .spd
        mov     dl, 2                   ; high speed
.spd:   ; the device inherits the place of the hub, one tier further down
        push    word [init_port]
        push    word [init_speed]
        push    dword [init_route]
        push    word [init_tier]
        push    word [init_tthub]
        push    word [init_rootport]
        push    bx
        mov     [init_speed], dl
        mov     ax, [hub_cur]
        dec     ax
        mov     [init_port], ax
        mov     al, [usbd_rootport+bx]
        mov     [init_rootport], al
        mov     al, [usbd_tier+bx]
        inc     ax
        mov     [init_tier], al
        call    port_route
        mov     [init_route], eax
        mov     al, [usbd_tthub+bx]     ; behind the same TT as the hub ...
        mov     ah, [usbd_ttport+bx]
        cmp     byte [usbd_speed+bx], 2 ; ... unless the hub is the TT
        jne     .tt
        cmp     dl, 2
        je      .tt
        mov     al, [usbd_addr+bx]
        call    is_xhci
        jne     .ttp
        push    bx
        movzx   bx, byte [xh_map+bx]
        mov     al, [xh_slot+bx]
        pop     bx
.ttp:   mov     ah, [hub_cur]
.tt:    mov     [init_tthub], ax
        push    word [hub_cur]          ; a hub behind it reuses these
        push    word [hub_ports]
        push    word [enum_hub]         ; (and enum_mode)
        mov     [enum_hub], bl
        call    usb_enum_device
        pop     word [enum_hub]
        pop     word [hub_ports]
        pop     word [hub_cur]
        pop     bx
        pop     word [init_rootport]
        pop     word [init_tthub]
        pop     word [init_tier]
        pop     dword [init_route]
        pop     word [init_speed]
        pop     word [init_port]
        ; #11: a full / low speed device behind a high speed hub on EHCI
        ; that stalls its device descriptor (step 5): (1) does it still
        ; answer at address 0, CLEAR_TT_BUFFER, enumerated again; (2) also
        ; the port reset again before SET_ADDRESS (as Windows and Linux)
        cmp     byte [enum_failed], 0
        je      .out
        cmp     byte [enum_step], 5
        jne     .out
        cmp     byte [enum_mode], 2
        jae     .out
        cmp     byte [usbd_speed+bx], 2 ; the hub is the TT
        jne     .out
        call    is_xhci
        je      .out
        cmp     byte [enum_mode], 0
        jne     .tt2
        push    bx                      ; device at address 0?
        movzx   bx, byte [enum_dev]
        mov     byte [usbd_addr+bx], 0
        mov     ax, 0680h
        mov     dx, 0100h
        xor     cx, cx
        mov     si, 8
        call    usb_control
        pop     bx
        mov     si, msg_addr0
        call    vprint_al
.tt2:   movzx   dx, byte [enum_dev]     ; CLEAR_TT_BUFFER(address, EP0)
        inc     dx
        add     dl, [usb_addr_base]
        shl     dx, 4
        mov     ax, 0823h
        mov     cx, 1                   ; TT 1 (single TT) ...
        xor     si, si
        push    dx
        call    usb_control
        pop     dx
        mov     ax, 0823h
        mov     cx, [hub_cur]           ; ... or the port's (multi TT)
        xor     si, si
        call    usb_control
        inc     byte [enum_mode]
        mov     al, [enum_mode]
        mov     si, msg_retry
        call    vprint_al
        jmp     .again
.out:   mov     byte [enum_mode], 0     ; (a hub_port around restores its own)
        ret

; #11: device BX full or low speed behind a hub (its requests pass a
; hub's transaction translator)?  CF if so
tt_slow:
        cmp     byte [usbd_tier+bx], 0
        je      .no
        cmp     byte [usbd_speed+bx], 2
        jae     .no
        stc
        ret
.no:    clc
        ret

; #11: such a device gets a pause of at least one tick (55 ms) before a
; request while it is set up: behind a high speed hub the next request
; follows within microseconds, and a Y-E Data USB floppy then answers
; descriptors with nothing and takes no command after SET_CONFIGURATION.
; (All registers kept.)
tt_pause:
        call    tt_slow
        jnc     .r
        push    bx
        mov     bx, 1
        call    delay_ticks
        pop     bx
.r:     ret

; port [hub_cur] of hub BX: reset -> AX = port status, CF if not enabled
hub_reset:
        mov     ax, 0323h               ; SET_FEATURE(PORT_RESET)
        mov     dx, 4
        mov     cx, [hub_cur]
        xor     si, si
        call    usb_control
        mov     di, 10
.rst:   push    bx
        mov     bx, 1
        call    delay_ticks
        pop     bx
        call    hub_status
        jc      .ret
        test    dl, 10h                 ; C_PORT_RESET
        jnz     .done
        dec     di
        jnz     .rst
        stc
        ret
.done:  push    ax
        mov     dx, 20                  ; CLEAR_FEATURE(C_PORT_RESET)
        call    hub_clear
        mov     dx, 16                  ; CLEAR_FEATURE(C_PORT_CONNECTION)
        call    hub_clear
        pop     ax
        test    al, 2                   ; enabled?
        jnz     .ret
        stc
.ret:   ret

; /V: message SI and AL in hex
vprint_al:
        cmp     byte [opt_verbose], 0
        je      .ret
        push    ax
        call    print
        pop     ax
        call    print_hex8
        mov     si, msg_crlf
        jmp     print
.ret:   ret

; route string of port [hub_cur] of hub BX -> EAX
port_route:
        mov     cl, [usbd_tier+bx]
        shl     cl, 2
        movzx   eax, byte [hub_cur]
        shl     eax, cl
        mov     si, bx
        shl     si, 2
        or      eax, [usbd_route+si]
        ret

; CLEAR_FEATURE DX of port [hub_cur] of hub BX
hub_clear:
        mov     ax, 0123h
        mov     cx, [hub_cur]
        xor     si, si
        jmp     usb_control

; GET_STATUS of port [hub_cur] of hub BX -> AX = status, DX = change
hub_status:
        mov     ax, 00A3h
        xor     dx, dx
        mov     cx, [hub_cur]
        mov     si, 4
        call    usb_control
        cmp     al, US_OK
        jne     .err
        mov     si, [bounce_ptr]
        mov     ax, [si]
        mov     dx, [si+2]
        clc
        ret
.err:   stc
        ret

; xHCI: describe high speed hub BX in its slot (hub, ports, TT think time)
xhci_hub_slot:
        push    bx
        movzx   si, byte [xh_map+bx]
        mov     ch, 1
        call    xh_inslot
        or      dword [di], 1 << 26     ; hub
        movzx   eax, byte [hub_ports]
        shl     eax, 24
        or      [di+4], eax
        movzx   eax, byte [hub_ttt]
        shl     eax, 16
        or      [di+8], eax
        mov     ax, XH_INCTX
        call    xa
        mov     dword [di+4], 1         ; slot context only
        call    xh_clr_trb
        mov     ax, XH_INCTX
        call    xa
        mov     [xh_trb], eax
        mov     eax, XT_CONFIG_EP
        call    xh_slotcmd
        pop     bx
        ret

hub_ports       db      0
hub_ttt         db      0
hub_cur         dw      0
new_class       db      0
init_tier       db      0
                db      0
init_rootport   db      0
                db      0
init_route      dd      0
init_tthub      db      0
init_ttport     db      0

xh_hcs1         dd      0
xh_hcs2         dd      0
xh_hcc          dd      0
xh_capoff       dw      0
xh_ports        dw      0
xh_psi          db      0
xh_count        db      0               ; xHCI devices, all controllers
xh_nhc          db      0               ; xHCI controllers
xh_mps0         dw      0
xh_dport        times XHCI_DEV db 0
xh_dpsi         times XHCI_DEV db 0
xh_dci_in       db      0
xh_dci_out      db      0
xh_nscr         dw      0
xh_scr_arr      dd      0
xh_xms          dw      0
xh_ctx_xh       dw      0               ; XMS block of the device contexts
xh_ctx_off      dd      0               ;   offset of the first one in it
xh_ctxp         dd      0
xms_move:
xms_mv_len      dd      0
                dw      0               ; source: conventional memory
xms_mv_src      dd      0
xms_mv_dh       dw      0
xms_mv_dst      dd      0

;-----------------------------------------------------------------------------
; EHCI: take over from the BIOS, reset, start, route the ports to EHCI,
; reset them; high speed devices are enumerated here, full / low speed
; devices are handed to the companion controller.  AL = controller index
;-----------------------------------------------------------------------------
ehci_init:
        mov     [init_hc], al
        movzx   bx, al
        mov     di, bx
        add     di, di
        mov     ax, [hc_bdf+di]
        mov     [pci_bdf], ax
        add     di, di
        mov     eax, [hc_base+di]       ; capability registers
        mov     [abar], eax
        mov     byte [cur_hc], 0FFh
        push    di
        xor     ax, ax
        call    reg_rd
        movzx   edx, al                 ; capability length
        mov     ax, 4
        call    reg_rd
        mov     [ehci_hcs], eax         ; ports, port power control
        mov     ax, 8
        call    reg_rd
        mov     [ehci_hcc], eax         ; 64 bit, extended capabilities
        pop     di
        add     [hc_base+di], edx       ; from now on: operational registers
        mov     al, [init_hc]
        call    hc_select

        ; BIOS handoff through USBLEGSUP in PCI config space
        movzx   di, byte [ehci_hcc+1]
        cmp     di, 40h
        jb      .reset
        call    pci_rd
        cmp     cl, 1                   ; USBLEGSUP capability
        jne     .reset
        test    ecx, 1 << 16            ; BIOS owned?
        jz      .smi
        or      ecx, 1 << 24            ; OS owned semaphore
        call    pci_wr
        mov     cx, 19                  ; wait up to 1 s
.own:   push    cx
        mov     bx, 1
        call    delay_ticks
        call    pci_rd
        pop     ax
        test    ecx, 1 << 16
        jz      .smi
        mov     cx, ax
        loop    .own
.smi:   add     di, 4                   ; no SMIs from the controller
        xor     ecx, ecx
        call    pci_wr

.reset: mov     ax, EHCI_USBCMD         ; stop
        call    reg_rd
        mov     ecx, eax
        and     cl, ~EC_RS
        mov     ax, EHCI_USBCMD
        call    reg_wr
        mov     ax, EHCI_USBSTS
        mov     ecx, ES_HALTED
        mov     edx, ecx
        mov     bx, 3
        call    wait_reg
        mov     ecx, EC_HCRESET
        mov     ax, EHCI_USBCMD
        call    reg_wr
        mov     ax, EHCI_USBCMD
        mov     ecx, EC_HCRESET
        xor     edx, edx
        mov     bx, 5
        call    wait_reg
        jc      .dead

        xor     ecx, ecx
        mov     ax, EHCI_USBINTR
        call    reg_wr
        test    byte [ehci_hcc], 1      ; 64 bit structures: upper half 0
        jz      .run
        mov     ax, EHCI_CTRLDSSEG
        call    reg_wr
.run:   mov     ecx, EC_ITC8 | EC_RS
        mov     ax, EHCI_USBCMD
        call    reg_wr
        mov     ax, EHCI_USBSTS
        mov     ecx, ES_HALTED
        xor     edx, edx
        mov     bx, 3
        call    wait_reg
        mov     ecx, 1                  ; ports to EHCI
        mov     ax, EHCI_CONFIGFLAG
        call    reg_wr
        mov     bx, 1
        call    delay_ticks
        call    ehci_own_qh

        ; port power, then each port
        movzx   cx, byte [ehci_hcs]
        and     cl, 0Fh
        mov     [ehci_ports], cx
        push    bx
        movzx   bx, byte [init_hc]
        mov     [hc_nports+bx], cl
        pop     bx
        test    byte [ehci_hcs], 10h    ; port power control
        jz      .powered
        xor     si, si
.pp:    cmp     si, [ehci_ports]
        jae     .ppw
        call    ehci_portreg
        call    reg_rd
        and     eax, ~EP_RWC
        or      eax, EP_PP
        mov     ecx, eax
        call    ehci_portreg
        call    reg_wr
        inc     si
        jmp     .pp
.ppw:   mov     bx, 1
        call    delay_ticks
.powered:
        xor     si, si
.port:  cmp     si, [ehci_ports]
        jae     .done
        mov     [init_port], si
        push    si
        call    ehci_port
        pop     si
        inc     si
        jmp     .port
.done:  ret
.dead:  cmp     byte [opt_quiet], 0
        jne     .done
        mov     si, msg_hc_dead
        jmp     print

; the second and every further EHCI: its own QH and qTDs (see eq_set),
; blocks of one page taken when the first of them is set up; with no page
; left it shares UD_QH as before
EQ_BLOCK        equ     UD_QTD + 3 * EHCI_QTD - UD_QH
ehci_own_qh:
        pushad
        mov     al, [eq_nhc]
        inc     byte [eq_nhc]
        or      al, al
        jz      .r                      ; the first: UD_QH
        cmp     word [eq_left], 0
        jne     .take
        call    alloc_page
        jc      .r
        mov     [eq_noff], ax
        mov     [eq_nphys], edx
        mov     word [eq_left], 1000h / EQ_BLOCK
.take:  movzx   bx, byte [init_hc]
        add     bx, bx
        mov     ax, [eq_noff]
        mov     [hc_qh+bx], ax
        add     bx, bx
        mov     eax, [eq_nphys]
        mov     [hc_qhp+bx], eax
        add     word [eq_noff], EQ_BLOCK
        add     dword [eq_nphys], EQ_BLOCK
        dec     word [eq_left]
.r:     popad
        ret
eq_nhc          db      0
eq_left         dw      0
eq_noff         dw      0
eq_nphys        dd      0

; AX = PORTSC register of port SI
ehci_portreg:
        mov     ax, si
        shl     ax, 2
        add     ax, EHCI_PORTSC
        ret

; reset port [init_port]; high speed device: enumerate, else companion
ehci_port:
        mov     si, [init_port]
        call    ehci_portreg
        mov     [port_reg], ax
        call    reg_rd
        test    al, EP_CCS
        jz      .out
        mov     edx, eax
        and     edx, EP_LS_MASK
        cmp     edx, EP_LS_K            ; low speed: companion
        je      .release
        and     eax, ~(EP_RWC | EP_PE)
        or      eax, EP_PR
        mov     ecx, eax
        mov     ax, [port_reg]
        call    reg_wr
        mov     bx, 1                   ; >= 50 ms
        call    delay_ticks
        mov     ax, [port_reg]
        call    reg_rd
        and     eax, ~(EP_RWC | EP_PR)
        mov     ecx, eax
        mov     ax, [port_reg]
        call    reg_wr
        mov     ax, [port_reg]
        mov     ecx, EP_PR
        xor     edx, edx
        mov     bx, 2
        call    wait_reg
        mov     bx, 1
        call    delay_ticks
        mov     ax, [port_reg]
        call    reg_rd
        test    al, EP_PE
        jz      .release                ; full speed device: companion
        mov     byte [init_speed], 2
        call    usb_enum_device
.out:   ret
.release:
        mov     byte [eh_handed], 1
        mov     ax, [port_reg]
        call    reg_rd
        and     eax, ~EP_RWC
        or      eax, EP_PO
        mov     ecx, eax
        mov     ax, [port_reg]
        call    reg_wr
        cmp     byte [opt_verbose], 0
        je      .out
        mov     si, msg_usbport
        call    print
        mov     ax, [init_port]
        call    print_dec
        mov     si, msg_companion
        jmp     print

ehci_hcs        dd      0
ehci_hcc        dd      0
ehci_ports      dw      0

;-----------------------------------------------------------------------------
; OHCI: take over, reset, start, power the root ports, enumerate them
; AL = controller index
;-----------------------------------------------------------------------------
ohci_init:
        mov     [init_hc], al
        mov     byte [cur_hc], 0FFh
        call    hc_select
        mov     ax, OHCI_REVISION
        call    reg_rd
        cmp     al, 10h
        jne     .dead

        mov     ax, OHCI_CONTROL        ; SMM BIOS driver active?
        call    reg_rd
        test    eax, OC_IR
        jz      .owned
        mov     ecx, OCS_OCR            ; ownership change request
        mov     ax, OHCI_CMDSTATUS
        call    reg_wr
        mov     ax, OHCI_CONTROL
        mov     ecx, OC_IR
        xor     edx, edx
        mov     bx, 19
        call    wait_reg
.owned:
        mov     ax, OHCI_FMINTERVAL     ; keep the frame interval
        call    reg_rd
        and     eax, 3FFFh
        jnz     .fi
        mov     ax, 2EDFh
.fi:    mov     [ohci_fi], eax
        mov     ecx, OCS_HCR            ; host controller reset
        mov     ax, OHCI_CMDSTATUS
        call    reg_wr
        mov     ax, OHCI_CMDSTATUS
        mov     ecx, OCS_HCR
        xor     edx, edx
        mov     bx, 2
        call    wait_reg
        jc      .dead

        ; HCCA of this controller, empty lists, no interrupts
        movzx   ax, byte [init_hc]
        shl     ax, 8
        add     ax, UD_HCCA
        call    ud_addr
        mov     ecx, eax
        mov     ax, OHCI_HCCA
        call    reg_wr
        xor     ecx, ecx
        mov     ax, OHCI_CTRLHEAD
        call    reg_wr
        mov     ax, OHCI_CTRLCUR
        call    reg_wr
        mov     ax, OHCI_BULKHEAD
        call    reg_wr
        mov     ax, OHCI_BULKCUR
        call    reg_wr
        mov     ecx, 0C000007Fh
        mov     ax, OHCI_INTDISABLE
        call    reg_wr
        mov     ecx, -1
        mov     ax, OHCI_INTSTATUS
        call    reg_wr

        ; frame interval, periodic start, operational
        mov     eax, [ohci_fi]
        sub     eax, 210
        imul    eax, eax, 6
        xor     edx, edx
        mov     ecx, 7
        div     ecx
        shl     eax, 16
        or      eax, [ohci_fi]
        or      eax, 80000000h          ; FIT
        mov     ecx, eax
        mov     ax, OHCI_FMINTERVAL
        call    reg_wr
        mov     eax, [ohci_fi]
        imul    eax, eax, 9
        xor     edx, edx
        mov     ecx, 10
        div     ecx
        mov     ecx, eax
        mov     ax, OHCI_PERSTART
        call    reg_wr
        mov     ecx, OC_CBSR3 | OC_OPER
        mov     ax, OHCI_CONTROL
        call    reg_wr

        ; root hub power
        mov     ax, OHCI_RHDESCA
        call    reg_rd
        mov     [ohci_rha], eax
        test    eax, 200h               ; no power switching
        jnz     .powered
        mov     ecx, 10000h             ; set global power
        mov     ax, OHCI_RHSTATUS
        call    reg_wr
        movzx   cx, byte [ohci_rha]
        xor     si, si
.pps:   jcxz    .ppw
        mov     ax, si
        shl     ax, 2
        add     ax, OHCI_RHPORT
        push    ecx
        mov     ecx, ORP_PPS
        call    reg_wr
        pop     ecx
        inc     si
        dec     cx
        jmp     .pps
.ppw:   mov     eax, [ohci_rha]         ; power on to power good
        shr     eax, 24
        shl     ax, 1                   ; 2 ms units
        mov     bx, 55
        xor     dx, dx
        div     bx
        inc     ax
        mov     bx, ax
        call    delay_ticks
.powered:
        mov     bx, 2                   ; devices settle after power up
        call    delay_ticks

        ; ports
        movzx   cx, byte [ohci_rha]
        cmp     cx, 15
        jbe     .np
        mov     cx, 15
.np:
        push    bx
        movzx   bx, byte [init_hc]
        mov     [hc_nports+bx], cl
        pop     bx
        xor     si, si
.port:  jcxz    .done
        push    cx
        push    si
        mov     [init_port], si
        call    ohci_port
        pop     si
        pop     cx
        inc     si
        dec     cx
        jmp     .port
.done:  ret
.dead:  cmp     byte [opt_quiet], 0
        jne     .done
        mov     si, msg_hc_dead
        call    print
        ret

; reset and enumerate root port [init_port] of controller [init_hc]
ohci_port:
        mov     ax, [init_port]
        shl     ax, 2
        add     ax, OHCI_RHPORT
        mov     [port_reg], ax
        call    reg_rd
        test    al, ORP_CCS
        jz      .out
        mov     ecx, ORP_PRS
        mov     ax, [port_reg]
        call    reg_wr
        mov     ax, [port_reg]
        mov     ecx, ORP_PRSC
        mov     edx, ecx
        mov     bx, 19
        call    wait_reg
        mov     ecx, ORP_CHANGES
        mov     ax, [port_reg]
        call    reg_wr
        mov     ax, [port_reg]
        call    reg_rd
        test    al, ORP_PES
        jz      .out
        xor     dl, dl                  ; full speed
        test    eax, ORP_LSDA
        jz      .speed
        inc     dl                      ; low speed
.speed: mov     [init_speed], dl
        mov     bx, 1                   ; reset recovery
        call    delay_ticks
        call    usb_enum_device
.out:   ret

init_hc         db      0
init_port       dw      0
init_speed      db      0
port_reg        dw      0
ohci_fi         dd      0
ohci_rha        dd      0

;-----------------------------------------------------------------------------
; Enumerate the device behind the port just reset (controller init_hc,
; speed init_speed): address, descriptors, configuration, mass storage
;-----------------------------------------------------------------------------
usb_enum_device:
        xor     bx, bx                  ; first free entry
.free:  cmp     bx, USB_MAX_DEV
        jae     .full
        cmp     byte [usbd_used+bx], 0
        je      .got
        inc     bx
        jmp     .free
.got:
        mov     [enum_dev], bl
        xor     eax, eax                ; /V: nothing read yet
        mov     [enum_failed], al
        mov     [new_vidpid], eax
        mov     [ehci_tok], eax
        mov     al, [init_hc]
        mov     [usbd_hc+bx], al
        mov     al, [init_port]
        mov     [usbd_port+bx], al
        mov     al, [init_speed]
        mov     [usbd_speed+bx], al
        mov     byte [usbd_addr+bx], 0
        mov     byte [usbd_hub+bx], 0
        cmp     byte [init_tier], 0     ; on a root port
        jne     .topo
        mov     al, [init_port]
        mov     [init_rootport], al
        mov     dword [init_route], 0
        mov     word [init_tthub], 0
.topo:  mov     al, [init_tier]
        mov     [usbd_tier+bx], al
        mov     al, [init_rootport]
        mov     [usbd_rootport+bx], al
        mov     al, [init_tthub]
        mov     [usbd_tthub+bx], al
        mov     al, [init_ttport]
        mov     [usbd_ttport+bx], al
        mov     si, bx
        shl     si, 2
        mov     eax, [init_route]
        mov     [usbd_route+si], eax
        mov     si, bx
        add     si, si
        mov     word [usbd_mps0+si], 8
        call    is_xhci
        jne     .desc8
        mov     byte [enum_step], 1
        call    xhci_new_dev            ; slot + address
        jc      .fail

.desc8: ; first 8 bytes of the device descriptor: max packet size of EP0
        mov     byte [enum_step], 2
        mov     ax, 0680h
        mov     dx, 0100h
        xor     cx, cx
        mov     si, 8
        call    enum_ctl
        cmp     al, US_OK
        jne     .fail
        mov     si, [bounce_ptr]
        movzx   ax, byte [si+7]
        or      al, al
        jz      .fail
        mov     si, bx
        add     si, si
        mov     [usbd_mps0+si], ax
        call    is_xhci
        jne     .setaddr
        mov     byte [enum_step], 3
        call    xhci_set_mps0
        jc      .fail
        jmp     .devdesc

.setaddr:
        cmp     byte [enum_mode], 2     ; #11: port reset again first
        je      .rs
        call    tt_slow                 ; (full / low speed behind a hub:
        jnc     .sa                     ;   always, as Windows and Linux)
.rs:
        push    bx
        movzx   bx, byte [enum_hub]
        call    hub_reset
        pop     bx
.sa:    mov     byte [enum_step], 4
        ; SET_ADDRESS
        mov     al, bl
        inc     al
        add     al, [usb_addr_base]
        mov     [new_addr], al
        mov     ax, 0500h
        movzx   dx, byte [new_addr]
        xor     cx, cx
        xor     si, si
        call    usb_control
        cmp     al, US_OK
        jne     .fail
        mov     al, [new_addr]
        mov     [usbd_addr+bx], al
        push    bx
        mov     bx, 1
        call    delay_ticks
        pop     bx

.devdesc:
        mov     byte [enum_step], 5
        ; whole device descriptor
        mov     ax, 0680h
        mov     dx, 0100h
        xor     cx, cx
        mov     si, 18
        call    enum_ctl
        cmp     al, US_OK
        jne     .fail
        mov     si, [bounce_ptr]
        mov     eax, [si+8]             ; vendor / product
        mov     [new_vidpid], eax
        mov     al, [si+4]              ; device class 9: hub
        mov     [new_class], al

        mov     byte [enum_step], 6
        ; configuration descriptor: first the header, then all of it
        mov     ax, 0680h
        mov     dx, 0200h
        xor     cx, cx
        mov     si, 9
        call    enum_ctl
        cmp     al, US_OK
        jne     .fail
        mov     si, [bounce_ptr]
        mov     ax, [si+2]
        cmp     ax, 1024
        jbe     .tl
        mov     ax, 1024
.tl:    mov     [cfg_len], ax
        mov     byte [enum_step], 7
        mov     si, ax
        mov     ax, 0680h
        mov     dx, 0200h
        xor     cx, cx
        call    enum_ctl
        cmp     al, US_OK
        jne     .fail
        cmp     byte [new_class], 09h
        je      .hub
        call    find_msc_interface
        jc      .nomsc
        call    is_xhci
        jne     .setcfg
        mov     byte [enum_step], 8
        call    xhci_config_eps
        jc      .fail

.setcfg:
        mov     byte [enum_step], 9
        ; SET_CONFIGURATION
        mov     si, [bounce_ptr]
        movzx   dx, byte [si+5]
        mov     ax, 0900h
        xor     cx, cx
        xor     si, si
        call    tt_pause
        call    usb_control
        cmp     al, US_OK
        jne     .fail
        call    tt_pause                ; #11: time to configure itself
        call    tt_pause
        mov     byte [usbd_togin+bx], 0
        mov     byte [usbd_togout+bx], 0

        ; GET_MAX_LUN (a stall means one LUN; bulk-only devices only)
        mov     byte [usbd_maxlun+bx], 0
        cmp     byte [usbd_proto+bx], 50h
        jne     .onelun
        mov     ax, 0FEA1h
        xor     dx, dx
        movzx   cx, byte [usbd_iface+bx]
        mov     si, 1
        call    usb_control
        cmp     al, US_OK
        jne     .onelun
        mov     si, [bounce_ptr]
        mov     al, [si]
        cmp     al, 15
        ja      .onelun
        mov     [usbd_maxlun+bx], al
.onelun:
        call    usbd_take               ; entry BX stays in use

        ; one ASPI target per LUN
        xor     cl, cl
.lun:   cmp     cl, [usbd_maxlun+bx]
        ja      .out
        push    bx
        push    cx
        mov     ch, cl
        mov     cl, bl
        call    usb_add_target
        pop     cx
        pop     bx
        inc     cl
        jmp     .lun
.out:   ret

.hub:   mov     byte [enum_step], 10
        mov     si, [bounce_ptr]        ; SET_CONFIGURATION
        movzx   dx, byte [si+5]
        mov     ax, 0900h
        xor     cx, cx
        xor     si, si
        call    usb_control
        cmp     al, US_OK
        jne     .fail
        mov     byte [usbd_hub+bx], 1
        call    usbd_take               ; entry BX stays in use
        call    usb_hub_scan
        mov     byte [enum_failed], 0   ; (set by a device behind it)
        ret

.nomsc: call    find_hid_functions      ; HID interfaces for client drivers
        jc      .notmsc
        mov     byte [enum_step], 11
        mov     si, [bounce_ptr]        ; SET_CONFIGURATION
        movzx   dx, byte [si+5]
        mov     ax, 0900h
        xor     cx, cx
        xor     si, si
        call    usb_control
        cmp     al, US_OK
        jne     .hidfail
        call    hid_setup               ; boot protocol, no idle reports
        call    xhci_config_hid         ; xHCI: its interrupt endpoints
        call    hid_reuse               ; the same functions enumerated again
        mov     al, [hid_new]
        add     [hid_count], al
        call    usbd_take               ; entry BX stays in use
        cmp     byte [opt_verbose], 0
        je      .out
        mov     si, msg_usb_hid
        call    print_usb_dev
        ret
.hidfail:
        mov     byte [hid_new], 0       ; its functions are not counted
        jmp     .fail
.notmsc:
        inc     byte [usb_addr_base]    ; keep its address in use
        call    xhci_drop_dev
        cmp     byte [opt_verbose], 0
        je      .out
        mov     si, msg_usb_other
        call    print_usb_dev
%ifndef XFERLOG                         ; (test builds: room for their log)
        mov     si, msg_cfgdump         ; its configuration descriptor
        call    print
        mov     si, [bounce_ptr]
        mov     cx, [cfg_len]
        cmp     cx, 32
        jbe     .dump
        mov     cx, 32
.dump:  jcxz    .dumped
        mov     al, ' '
        call    putc
        lodsb
        call    print_hex8
        loop    .dump
.dumped:
%endif
        mov     si, msg_crlf
        jmp     print
.fail:  mov     [enum_st], al
        mov     byte [enum_failed], 1
        call    xhci_drop_dev
        jmp     print_fail
.full:  mov     si, msg_too_many
        jmp     print

; mark USB device entry BX as used, usbd_count = highest used entry + 1
usbd_take:
        mov     byte [usbd_used+bx], 1
        push    ax
        mov     al, bl
        inc     al
        cmp     al, [usbd_count]
        jbe     .out
        mov     [usbd_count], al
.out:   pop     ax
        ret

; message SI for the device on [init_port]
; /V: "port n: USB device vvvv:pppp does not answer (step s, status x)",
; the step of usb_enum_device (12: hub descriptor) and US_ status
print_fail:
        cmp     byte [opt_verbose], 0
        je      .out
        mov     si, msg_usb_fail
        call    print_usb_dev
        movzx   ax, byte [enum_step]
        call    print_dec
        mov     si, msg_usb_fail2
        call    print
        mov     al, [enum_st]
        call    print_hex8
        cmp     al, US_BADDESC          ; the bytes that came
        jne     .tok
        mov     si, msg_usb_got
        call    print
        mov     ax, [ux_actual]
        call    print_dec
.tok:   mov     eax, [ehci_tok]         ; EHCI: the halted qTD's token
        or      eax, eax
        jz      .end
        mov     si, msg_usb_tok
        call    print
        mov     eax, [ehci_tok]
        call    print_hex32
.end:   mov     si, msg_usb_fail3
        jmp     print
.out:   ret

; usb_control for a descriptor while enumerating: up to 3 tries, 110 ms
; apart (slow devices, a split transaction lost on the way)
; The answer must be the descriptor asked for (DH = type): a request that
; ends without data leaves the previous one in the buffer (#11: a split
; transaction on VIA EHCI), status 04 then.
enum_ctl:
        call    tt_pause                ; #11
        mov     byte [enum_try], 3
.again: pusha
        mov     di, [bounce_ptr]        ; no answer: no valid type there
        mov     word [di], 0FFFFh
        call    usb_control
        mov     [enum_st], al
        popa
        cmp     byte [enum_st], US_OK
        jne     .retry
        push    di
        mov     di, [bounce_ptr]
        cmp     [di+1], dh
        pop     di
        je      .ret
        mov     byte [enum_st], US_BADDESC
.retry: dec     byte [enum_try]
        jz      .ret
        push    bx
        mov     bx, 2
        call    delay_ticks
        pop     bx
        jmp     .again                  ; AX..SI: the same request again
.ret:   mov     al, [enum_st]
        ret

%ifdef XFERLOG
; test builds: a failed transfer while initialising -> one /V line
;   "      xfer aa/ee: status s, bytes n, qTD t"  (address / endpoint, 80h = IN)
xfer_log:
        cmp     al, US_OK
        je      .ret
        pusha
        push    ax
        mov     si, msg_xfer
        call    print
        movzx   bx, byte [ux_dev]
        mov     al, [usbd_addr+bx]
        call    print_hex8
        mov     al, '/'
        call    putc
        mov     al, [ux_in]
        ror     al, 1
        or      al, [ux_ep]
        call    print_hex8
        mov     si, msg_usb_fail2
        call    print
        pop     ax
        call    print_hex8
        mov     si, msg_usb_got
        call    print
        mov     ax, [ux_actual]
        call    print_dec
        mov     eax, [ehci_tok]
        or      eax, eax
        jz      .end
        mov     si, msg_usb_tok
        call    print
        mov     eax, [ehci_tok]
        call    print_hex32
        mov     eax, [ehci_cur]         ; timeout: the QH's current qTD
        or      eax, eax
        jz      .end
        mov     al, ' '
        call    putc
        mov     eax, [ehci_cur]
        call    print_hex32
.end:   mov     si, msg_crlf
        call    print
        popa
.ret:   ret
msg_xfer        db      '      xfer ', 0
%endif

print_usb_dev:
        push    si
        mov     si, msg_usbport
        call    print
        mov     ax, [init_port]
        call    print_dec
        mov     si, msg_vidpid
        call    print
        mov     ax, [new_vidpid]
        call    print_hex16
        mov     al, ':'
        call    putc
        mov     ax, [new_vidpid+2]
        call    print_hex16
        pop     si
        jmp     print

; HID interfaces (class 3, alternate setting 0, with an interrupt IN
; endpoint) in the configuration descriptor in the bounce buffer: entries
; hid_count .. hid_count + hid_new - 1 for device BX (counted by the
; caller once the device is configured).  CF if there is none.
find_hid_functions:
        push    bx
        mov     byte [hid_new], 0
        mov     si, [bounce_ptr]
        mov     di, si
        add     di, [cfg_len]
        xor     dl, dl                  ; inside a HID interface without EP
.walk:  cmp     si, di
        jae     .end
        movzx   ax, byte [si]
        or      al, al
        jz      .end
        movzx   bp, byte [hid_count]
        add     bp, [ds:hid_new_w]
        cmp     byte [si+1], 4          ; interface
        jne     .ep
        xor     dl, dl
        cmp     byte [si+5], 03h        ; HID
        jne     .adv
        cmp     byte [si+3], 0          ; alternate setting 0
        jne     .adv
        cmp     bp, HID_MAX
        jae     .adv
        mov     cl, [si+2]
        mov     [ds:hidf_iface+bp], cl
        mov     cl, [si+6]
        mov     [ds:hidf_sub+bp], cl
        mov     cl, [si+7]
        mov     [ds:hidf_proto+bp], cl
        mov     dl, 1
        jmp     .adv
.ep:    cmp     byte [si+1], 5
        jne     .adv
        or      dl, dl
        jz      .adv
        mov     cl, [si+3]
        and     cl, 3
        cmp     cl, 3                   ; interrupt
        jne     .adv
        test    byte [si+2], 80h        ; IN
        jz      .adv
        mov     cl, [si+2]
        and     cl, 0Fh
        mov     [ds:hidf_ep+bp], cl
        mov     cl, [si+6]
        mov     [ds:hidf_ival+bp], cl
        mov     [ds:hidf_dev+bp], bl
        mov     byte [ds:hidf_tog+bp], 0
        mov     byte [ds:hidf_run+bp], 0
        add     bp, bp
        mov     cx, [si+4]
        and     cx, 07FFh
        mov     [ds:hidf_mps+bp], cx
        mov     cx, [new_vidpid]
        mov     [ds:hidf_vid+bp], cx
        mov     cx, [new_vidpid+2]
        mov     [ds:hidf_pid+bp], cx
        inc     byte [hid_new]
        xor     dl, dl                  ; one endpoint per interface
.adv:   add     si, ax
        jmp     .walk
.end:   pop     bx
        cmp     byte [hid_new], 1
        ret                             ; CF: none (0 < 1)

; New functions of device BX (hid_count .. + hid_new - 1) that a device
; which is gone had (the same interface, vendor and product; its entry no
; longer used, or this entry again): enumerated anew after /H saw a change
; on its root port (a hub's port reset sets that change again on some
; controllers), or plugged in again.  They take the old function's number,
; so the list does not grow (each key came twice through USBHID) and a
; client keeps the number; the old pipe is stopped, and whether its queue
; head is in the schedule is kept.
hid_reuse:
        pusha
        mov     [hr_dev], bl
        movzx   di, byte [hid_count]    ; DI: a new one
.n:     mov     al, [hid_count]
        add     al, [hid_new]
        movzx   bp, al                  ; BP: end of the new ones
        cmp     di, bp
        jae     .out
        xor     si, si                  ; SI: an old one
.o:     movzx   ax, byte [hid_count]
        cmp     si, ax
        jae     .keep
        mov     al, [hidf_iface+si]
        cmp     al, [hidf_iface+di]
        jne     .on
        mov     bx, si
        add     bx, bx
        mov     ax, [hidf_vid+bx]
        mov     dx, [hidf_pid+bx]
        mov     bx, di
        add     bx, bx
        cmp     ax, [hidf_vid+bx]
        jne     .on
        cmp     dx, [hidf_pid+bx]
        jne     .on
        movzx   bx, byte [hidf_dev+si]
        mov     al, [usbd_hc+bx]        ; on the same controller (its QH
        push    bx                      ; is in that one's schedule)
        movzx   bx, byte [hr_dev]
        cmp     al, [usbd_hc+bx]
        pop     bx
        jne     .on
        cmp     bl, [hr_dev]
        je      .take
        cmp     byte [usbd_used+bx], 0
        jne     .on
.take:  mov     al, [hidf_lnk+si]
        xchg    si, di                  ; the new one over the old one
        call    hid_copy
        xchg    si, di
        mov     [hidf_lnk+si], al
        mov     byte [hidf_run+si], 0
        lea     si, [bp-1]              ; the last new one into its place
        call    hid_copy
        dec     byte [hid_new]
        jmp     .n
.on:    inc     si
        jmp     .o
.keep:  inc     di
        jmp     .n
.out:   popa
        ret

; HID function SI copied to DI (all its fields); keeps all registers
hid_copy:
        pusha
        mov     bx, hid_barr
.b:     mov     bp, [bx]
        mov     al, [ds:bp+si]
        mov     [ds:bp+di], al
        inc     bx
        inc     bx
        cmp     bx, hid_warr
        jb      .b
        add     si, si
        add     di, di
.w:     mov     bp, [bx]
        mov     ax, [ds:bp+si]
        mov     [ds:bp+di], ax
        inc     bx
        inc     bx
        cmp     bx, hid_wend
        jb      .w
        popa
        ret

hr_dev          db      0
hid_barr        dw      hidf_dev, hidf_iface, hidf_sub, hidf_proto, hidf_ep
                dw      hidf_ival, hidf_tog, hidf_run, hidf_lnk, hidf_ring
                dw      hidf_dci, hidf_xq, hidf_xcc
hid_warr        dw      hidf_mps, hidf_vid, hidf_pid, hidf_xres
hid_wend:

; the new HID functions of device BX: SET_PROTOCOL(boot) for boot devices,
; SET_IDLE(0) (reports only on changes); stalls are ignored
hid_setup:
        movzx   di, byte [hid_count]
        movzx   bp, byte [hid_new]
        add     bp, di
.f:     cmp     di, bp
        jae     .out
        movzx   cx, byte [hidf_iface+di]
        cmp     byte [hidf_sub+di], 1   ; boot interface subclass
        jne     .idle
        mov     ax, 0B21h               ; SET_PROTOCOL, class, interface
        xor     dx, dx                  ; 0 = boot protocol
        xor     si, si
        push    di
        push    bp
        call    usb_control
        pop     bp
        pop     di
.idle:  movzx   cx, byte [hidf_iface+di]
        mov     ax, 0A21h               ; SET_IDLE
        xor     dx, dx                  ; duration 0: only on changes
        xor     si, si
        push    di
        push    bp
        call    usb_control
        pop     bp
        pop     di
        inc     di
        jmp     .f
.out:   ret

hid_new         db      0
                db      0               ; hid_new as a word (high byte 0)
hid_new_w       equ     hid_new

; mass storage interface (class 8, bulk-only protocol 50h) in the
; configuration descriptor in the bounce buffer -> usbd_iface / endpoints of
; device BX.  CF if there is none.
find_msc_interface:
        push    bx
        mov     si, [bounce_ptr]
        mov     di, si
        add     di, [cfg_len]           ; end
        mov     byte [usbd_epin+bx], 0
        mov     byte [usbd_epout+bx], 0
        mov     byte [usbd_epint+bx], 0
        mov     byte [usbd_togint+bx], 0
        xor     dl, dl                  ; inside a suitable interface?
        xor     dh, dh                  ; found one
.walk:  cmp     si, di
        jae     .end
        movzx   ax, byte [si]
        or      al, al
        jz      .end
        mov     cl, [si+1]
        cmp     cl, 4                   ; interface
        jne     .ep
        or      dh, dh                  ; the next interface ends ours
        jnz     .end
        xor     dl, dl
        cmp     byte [si+5], 08h        ; mass storage
        jne     .adv
        mov     cl, [si+7]              ; bulk-only, CBI, CB
        cmp     cl, 50h
        je      .proto
        cmp     cl, 01h
        ja      .adv
.proto: mov     [usbd_proto+bx], cl
        mov     byte [usbd_noresid+bx], 0
        mov     cl, [si+6]
        mov     [usbd_sub+bx], cl
        mov     cl, [si+2]
        mov     [usbd_iface+bx], cl
        mov     dl, 1
        mov     dh, 1
        jmp     .adv
.ep:    cmp     cl, 5                   ; endpoint of our interface
        jne     .adv
        or      dl, dl
        jz      .adv
        mov     cl, [si+3]
        and     cl, 3
        cmp     cl, 3                   ; interrupt IN: CBI status
        je      .intr
        cmp     cl, 2                   ; bulk
        jne     .adv
        push    si
        mov     cl, [si+2]
        mov     cx, [si+4]
        and     cx, 07FFh
        push    cx
        mov     cl, [si+2]
        mov     si, bx
        add     si, si
        test    cl, 80h
        jz      .out_ep
        and     cl, 0Fh
        mov     [usbd_epin+bx], cl
        pop     word [usbd_mpsin+si]
        jmp     .ep_done
.out_ep:
        mov     [usbd_epout+bx], cl
        pop     word [usbd_mpsout+si]
.ep_done:
        pop     si
        jmp     .adv
.intr:  test    byte [si+2], 80h
        jz      .adv
        mov     cl, [si+2]
        and     cl, 0Fh
        mov     [usbd_epint+bx], cl
        push    si
        mov     cx, [si+4]
        and     cx, 07FFh
        mov     si, bx
        add     si, si
        mov     [usbd_mpsint+si], cx
        pop     si
.adv:   add     si, ax
        jmp     .walk
.end:   pop     bx
        cmp     byte [usbd_proto+bx], 00h ; CBI without interrupt pipe: CB
        jne     .eps
        cmp     byte [usbd_epint+bx], 0
        jne     .eps
        mov     byte [usbd_proto+bx], 01h
.eps:   cmp     byte [usbd_epin+bx], 0
        je      .none
        cmp     byte [usbd_epout+bx], 0
        je      .none
        clc
        ret
.none:  stc
        ret

; /L: AL = the target after the highest one in use (7 left out); CF if
; there is none
new_lun_target:
        push    bx
        mov     al, 0FFh
        xor     bx, bx
.e:     cmp     bl, [dev_count]
        jae     .got
        cmp     byte [dev_trans+bx], TR_NONE
        je      .n
        cmp     al, 0FFh
        je      .take
        cmp     [dev_tgt+bx], al
        jbe     .n
.take:  mov     al, [dev_tgt+bx]
.n:     inc     bx
        jmp     .e
.got:   inc     al
        cmp     al, HA_TARGET_ID
        jne     .chk
        inc     al
.chk:   cmp     al, MAX_DEV
        cmc
        pop     bx
        ret

l_tgt           db      0               ; /L: target of the device's LUN 0
hot_want        db      0FFh            ; /H: slot for a re-enumerated device

; BX = the next new target: target 7 is the adapter, it is left out
next_target:
        cmp     bx, HA_TARGET_ID
        jne     .out
        mov     byte [dev_trans+bx], TR_NONE
        mov     byte [dev_type+bx], 0
        inc     bx
.out:   ret

; register LUN CH of USB device CL as the next ASPI target
usb_add_target:
        cmp     byte [opt_lun], 0       ; /L: LUN 1.. under the target of
        je      .lun0                   ; LUN 0, in an unused entry
        or      ch, ch
        jz      .lun0
        xor     bx, bx
.free:  cmp     bl, [dev_count]
        jae     .append
        cmp     byte [dev_trans+bx], TR_NONE
        je      .lunent
        inc     bx
        jmp     .free
.append:
        cmp     bx, MAX_DEV
        jae     .out
.lunent:
        mov     al, [l_tgt]
        mov     [dev_tgt+bx], al
        mov     [dev_lun+bx], ch
        jmp     .take
.lun0:  movzx   bx, byte [dev_count]
        cmp     byte [hot_slots], 0     ; hot plug: first empty slot
        je      .new
        movzx   bx, byte [hot_want]     ; a port reset: the slot it had
        cmp     bl, [dev_count]
        jae     .first
        cmp     byte [dev_trans+bx], TR_EMPTY
        je      .took
.first: xor     bx, bx
.slot:  cmp     bl, [dev_count]
        jae     .new
        cmp     byte [dev_trans+bx], TR_EMPTY
        je      .took
        inc     bx
        jmp     .slot
.new:   call    next_target
        cmp     bx, MAX_DEV
        jae     .out
        mov     [dev_tgt+bx], bl        ; target = entry
        mov     byte [dev_lun+bx], 0
        cmp     byte [opt_lun], 0
        je      .took
        call    new_lun_target          ; /L: the next unused target
        jc      .out
        mov     [dev_tgt+bx], al
.took:  mov     al, [dev_tgt+bx]
        mov     [l_tgt], al
.take:  mov     di, bx
        add     di, di
        mov     [dev_port+di], cx
        mov     byte [dev_trans+bx], TR_USB
        mov     byte [dev_flags+bx], DF_CDB16
        mov     byte [dev_quirk+bx], 0
        mov     al, [init_port]
        mov     [dev_pnum+bx], al
        mov     byte [dev_type+bx], 1Fh
        mov     byte [id_model], 0
        call    inquiry_dev
        mov     si, [bounce_ptr]        ; vendor and product for the listing
        mov     di, id_model
        push    es
        push    cs
        pop     es
        add     si, 8
        mov     cx, 24
        rep     movsb
        pop     es
        mov     byte [di], 0
        call    probe_mode6
        cmp     bl, [dev_count]         ; a new target (not a slot)
        jb      .slotted
        lea     ax, [bx+1]
        mov     [dev_count], al
.slotted:
        mov     al, [hot_active]        ; plugged in later: unit attention
        mov     [dev_ua+bx], al
        cmp     byte [opt_quiet], 0
        jne     .out
        call    print_dev
.out:   ret

; does target BX take MODE SENSE(6)?  If it rejects the opcode (sense
; 05/20, typical for ATAPI devices behind a USB bridge) or never answers it,
; MODE SENSE/SELECT(6) are translated to their 10 byte forms.  CD/DVD drives
; get the 10 byte forms without asking, as from Linux and Windows: some USB
; CD firmware (SMI 3255/3257) hangs on the 6 byte ones.  So do UFI and
; SFF-8070i drives (USB floppies, LS-120), whose command sets have only the
; 10 byte forms, as with Linux: a Generic USB-FDD 08EC:0822 took the 6 byte
; form for a 10 byte one without a length, sent all of its mode data, and
; after that babble repeated the packet for every later command (#15)
probe_mode6:
        cmp     byte [dev_type+bx], 5
        je      .set
        push    bx
        add     bx, bx
        movzx   bx, byte [dev_port+bx]
        mov     al, [usbd_sub+bx]
        pop     bx
        cmp     al, 04h                 ; UFI
        je      .set
        cmp     al, 05h                 ; SFF-8070i
        je      .set
        call    .clear
        mov     byte [cdb_buf], SCSI_MODE_SENSE6
        mov     byte [cdb_buf+2], 3Fh
        mov     byte [cdb_buf+4], 4
        mov     ecx, 4
        xor     dl, dl
        call    packet_bounce
        cmp     al, XR_TIMEOUT
        je      .set
        cmp     al, XR_CHECK
        jne     .out
        call    .clear
        mov     byte [cdb_buf], SCSI_REQUEST_SENSE
        mov     byte [cdb_buf+4], 18
        mov     ecx, 18
        xor     dl, dl
        call    packet_bounce
        cmp     al, XR_OK
        jne     .out
        mov     si, [bounce_ptr]
        mov     al, [si+2]
        and     al, 0Fh
        cmp     al, SENSE_ILLEGAL_REQUEST
        jne     .out
        cmp     byte [si+12], 20h       ; invalid command operation code
        jne     .out
.set:   or      byte [dev_flags+bx], DF_MS10
.out:   ret
.clear: xor     eax, eax
        mov     [cdb_buf], eax
        mov     [cdb_buf+4], eax
        mov     [cdb_buf+8], eax
        mov     [cdb_buf+12], eax
        ret

usb_addr_base   db      0
new_addr        db      0
new_vidpid      dd      0
cfg_len         dw      0

msg_uhci        db      '  UHCI ', 0
msg_ohci        db      '  OHCI ', 0
msg_ehci        db      '  EHCI ', 0
msg_xhci        db      '  xHCI ', 0
msg_hc_at       db      'controller ', 0
msg_hc_later    db      ' (not supported yet)', 13, 10, 0
msg_hc_dead     db      '    controller does not respond', 13, 10, 0
msg_usbport     db      '    port ', 0
msg_status      db      ': UHCI status ', 0
msg_no_enable   db      ': device does not enable', 13, 10, 0
eh_handed       db      0               ; EHCI gave a device to a companion
msg_vidpid      db      ': USB device ', 0
msg_usb_other   db      ' is not a bulk-only mass storage device', 13, 10, 0
%ifndef XFERLOG
msg_cfgdump     db      '    configuration:', 0
%endif
msg_usb_hid     db      ' is a HID device (for USBHID.SYS)', 13, 10, 0
msg_usb_fail    db      ' does not answer (step ', 0
msg_usb_fail2   db      ', status ', 0
msg_usb_fail3   db      ')', 13, 10, 0
msg_usb_tok     db      ', qTD ', 0
msg_usb_got     db      ', bytes ', 0
enum_try        db      0
enum_failed     db      0
enum_dev        db      0
enum_hub        db      0
enum_mode       db      0               ; hub_port's retries (#11)
msg_addr0       db      '    at address 0: status ', 0
msg_retry       db      '    hub port retry ', 0
enum_step       db      0
enum_st         db      0
msg_bar_high    db      ' BAR above 4 GB: load PCI4G.SYS', 13, 10, 0
msg_hc_unused   db      ' not used (AMD-8111 erratum)', 13, 10, 0
msg_xroute      db      'xHCI: Intel port routing ', 0
%ifdef XFERLOG                          ; (test builds: room for their log)
msg_xhci_skip   db      ' skipped (no /X)', 13, 10, 0
%else
msg_xhci_skip   db      ' skipped (/X takes it over; a USB keyboard or mouse on it', 13, 10
                db      '    then only works again after a reboot)', 13, 10, 0
%endif
msg_xhci_one    db      '    too many xHCI controllers', 13, 10, 0
msg_xhci_scr    db      '    needs scratchpad memory from XMS (HIMEM.SYS)', 13, 10, 0
%ifdef XFERLOG
msg_companion   db      ': FS/LS, to companion', 13, 10, 0
%else
msg_companion   db      ': full / low speed device, handed to the companion', 13, 10, 0
%endif

;-----------------------------------------------------------------------------
; amis_install: with HID functions, take a free AMIS multiplex number and
; hook INT 2Dh (client drivers such as USBHID.SYS find us there)
;-----------------------------------------------------------------------------
amis_install:
        cmp     byte [hid_count], 0
        je      .out
        call    hid_pipes_init
        push    es
        xor     ax, ax
        mov     es, ax
        mov     ax, [es:2Dh*4]
        or      ax, [es:2Dh*4+2]
        jnz     .scan
        mov     word [amis_int2d.old], amis_iret ; no AMIS handler yet
        mov     [amis_int2d.old+2], cs
        mov     byte [amis_mux], 0
        jmp     .hook
.scan:  xor     bx, bx                  ; BH = multiplex number
        mov     byte [amis_free], 0FFh
.next:  mov     ah, bh
        xor     al, al
        push    bx
        int     2Dh
        pop     bx
        or      al, al
        jnz     .used
        cmp     byte [amis_free], 0FFh
        jne     .n
        mov     [amis_free], bh
        jmp     .n
.used:  cmp     al, 0FFh                ; ours already there?
        jne     .n
        push    ds
        mov     ds, dx
        mov     si, di
        push    cs
        pop     es
        mov     di, amis_sig
        mov     cx, 16
        repe    cmpsb
        pop     ds
        je      .done                   ; another EUSBASPI serves them
.n:     inc     bh
        jnz     .next
        mov     al, [amis_free]
        cmp     al, 0FFh
        je      .done                   ; all 256 taken
        mov     [amis_mux], al
        mov     ax, 352Dh
        int     21h
        mov     [amis_int2d.old], bx
        mov     [amis_int2d.old+2], es
.hook:  mov     ax, 252Dh
        mov     dx, amis_int2d
        int     21h
        cmp     byte [opt_verbose], 0
        je      .done
        mov     si, msg_hid1
        call    print
        movzx   ax, byte [hid_count]
        call    print_dec
        mov     si, msg_hid2
        call    print
        movzx   ax, byte [amis_mux]
        call    print_hex16
        mov     si, msg_crlf
        call    print
.done:  pop     es
.out:   ret

amis_free       db      0FFh
msg_hid1        db      'USB HID interfaces for client drivers: ', 0
msg_hid2        db      ', AMIS multiplex ', 0

;-----------------------------------------------------------------------------
; hid_pipes_init: the HID page, and an own frame list for every UHCI
; controller with HID functions (XMS if there is some: the list is only
; written here; else a DMA page)
;-----------------------------------------------------------------------------
hid_pipes_init:
        call    alloc_page
        jc      .out                    ; no pipes (the API says 5)
        mov     [hid_page], ax
        mov     [phys_hid], edx
        mov     ax, UD_UQH
        call    ud_addr
        mov     [phys_uqh], eax
        xor     cx, cx                  ; controller
.hc:    cmp     cl, [usb_hc_count]
        jae     .out
        movzx   si, cl
        cmp     byte [hc_type+si], HC_UHCI
        je      .want
        cmp     byte [hc_type+si], HC_OHCI
        je      .want
        cmp     byte [hc_type+si], HC_EHCI
        jne     .next
.want:  xor     bx, bx                  ; a HID function on it?
.f:     cmp     bl, [hid_count]
        jae     .next
        movzx   di, byte [hidf_dev+bx]
        cmp     [usbd_hc+di], cl
        je      .uhci
        inc     bx
        jmp     .f
.uhci:  push    cx
        cmp     byte [hc_type+si], HC_OHCI
        je      .ohci
        cmp     byte [hc_type+si], HC_EHCI
        je      .ehci
        call    uhci_own_fl
        pop     cx
        jmp     .next
.ohci:  call    ohci_periodic
        pop     cx
        jmp     .next
.ehci:  call    ehci_periodic
        pop     cx
.next:  inc     cx
        jmp     .hc
.out:   ret

; controller SI (UHCI): head and tail queue head, frame list -> uhc_fl
uhci_own_fl:
        call    hid_hcp                 ; DI = head QH, EAX = its address
        mov     edx, eax
        add     eax, 16
        or      al, 2
        mov     [di], eax               ; head -> tail
        mov     dword [di+4], 1
        mov     dword [di+16], 1        ; tail: end (idle)
        mov     dword [di+20], 1
        or      dl, 2                   ; frame list entries: head QH
        call    fl_alloc
        jc      .out
        shl     si, 2
        mov     [uhc_fl+si], edx
        shr     si, 2
        mov     ax, si                  ; switch the controller over
        call    hc_select
        mov     eax, [phys_fl_idle]
        call    uhci_set_fl
.out:   ret

; a frame list of 1024 entries EDX for controller SI -> EDX its physical
; address (4 KB aligned: XMS if there, else a DMA page); CF if no memory
fl_alloc:
        push    si
        mov     di, [bounce_ptr]        ; the list, built in the bounce page
        mov     cx, 1024
.fill:  mov     [di], edx
        add     di, 4
        loop    .fill
        pop     si
        cmp     dword [xms_entry], 0
        je      .conv
        mov     ah, 09h                 ; 8 KB XMS (4 KB aligned inside)
        mov     dx, 8
        call    far [xms_entry]
        cmp     ax, 1
        jne     .conv
        mov     [hx_move+10], dx        ; destination handle
        push    dx
        mov     ah, 0Ch                 ; lock -> DX:BX linear address
        call    far [xms_entry]
        pop     cx
        cmp     ax, 1
        jne     .xfree
        shl     edx, 16
        mov     dx, bx
        mov     eax, edx
        push    ecx
        mov     ecx, 2000h
        call    xms_phys
        pop     ecx
        jc      .xunlock
        mov     edx, eax
        add     eax, 0FFFh
        and     ax, 0F000h
        push    eax
        sub     eax, edx                ; offset of the aligned list
        mov     [hx_move+12], eax
        mov     ax, [bounce_ptr]
        mov     [hx_move+6], ax         ; source: the bounce page
        mov     [hx_move+8], cs
        push    si
        mov     si, hx_move
        mov     ah, 0Bh
        call    far [xms_entry]
        pop     si
        pop     edx
        cmp     ax, 1
        jne     .fail                   ; (the block stays allocated)
        clc
        ret
.xunlock:
        mov     dx, cx
        mov     ah, 0Dh
        push    cx
        call    far [xms_entry]
        pop     cx
.xfree: mov     dx, cx
        mov     ah, 0Ah
        call    far [xms_entry]
.conv:  call    alloc_page              ; no XMS: a DMA page
        jc      .fail
        push    si
        push    es
        push    cs
        pop     es
        mov     si, [bounce_ptr]
        mov     di, [ud_base]
        add     di, ax
        mov     cx, 1024
        cld
        rep     movsd
        pop     es
        pop     si
        clc
        ret
.fail:  stc
        ret

hx_move         dd      4096            ; XMS move: length
                dw      0               ; source handle 0: real mode address
                dd      0               ; source offset:segment
                dw      0               ; destination handle
                dd      0               ; destination offset

; controller SI (OHCI): head ED (skipped) in all 32 entries of the HCCA's
; interrupt table, periodic list on
ohci_periodic:
        call    hid_hcp
        mov     dword [di], OED_SKIP
        mov     dword [di+4], 0
        mov     dword [di+8], 0
        mov     dword [di+12], 0
        mov     edx, eax
        push    es
        push    cs
        pop     es
        mov     ax, si                  ; HCCA: UD_HCCA + controller * 256
        shl     ax, 8
        add     ax, UD_HCCA
        call    ud_addr
        mov     eax, edx
        mov     cx, 32
        cld
        rep     stosd
        pop     es
        mov     ax, si
        call    hc_select
        mov     ax, OHCI_CONTROL
        call    reg_rd
        mov     ecx, eax
        or      cl, 04h                 ; PLE
        mov     ax, OHCI_CONTROL
        call    reg_wr
        ret

; controller SI (EHCI): head QH (never active) in all entries of its own
; periodic frame list, periodic schedule on
EHCI_FRINDEX    equ     0Ch
EHCI_PERIODIC   equ     14h
EC_PSE          equ     10h
ES_PSS          equ     4000h

ehci_periodic:
        call    hid_hcp
        push    di
        mov     cx, 16
.clr:   mov     dword [di], 0
        add     di, 4
        loop    .clr
        pop     di
        mov     dword [di], 1           ; link: none (yet)
        mov     dword [di+4], 0         ; address 0, endpoint 0, full speed
        mov     dword [di+8], (1 << 30) | 01h
        mov     dword [di+16], 1        ; overlay: no qTD, inactive
        mov     dword [di+20], 1
        mov     edx, eax
        or      dl, 2
        call    fl_alloc
        jc      .out
        mov     ax, si
        call    hc_select
        mov     ecx, edx
        mov     ax, EHCI_PERIODIC
        call    reg_wr
        mov     ax, EHCI_USBCMD
        call    reg_rd
        mov     ecx, eax
        and     cl, ~0Ch                ; 1024 entries
        or      cl, EC_PSE
        mov     ax, EHCI_USBCMD
        call    reg_wr
        push    bx
        mov     ax, EHCI_USBSTS
        mov     ecx, ES_PSS
        mov     edx, ecx
        mov     bx, 3
        call    wait_reg
        pop     bx
        jc      .out
        mov     cx, si
        mov     ax, 1
        shl     ax, cl
        or      [eh_ok], ax
.out:   ret

; xHCI device BX with HID functions hid_count .. + hid_new - 1: their
; interrupt IN endpoints on rings 1-3 (Configure Endpoint)
xhci_config_hid:
        movzx   si, byte [usbd_hc+bx]
        cmp     byte [hc_type+si], HC_XHCI
        jne     .ret
        pusha
        movzx   si, byte [xh_map+bx]
        movzx   di, byte [hid_count]
        mov     cx, 0100h               ; CL: highest DCI, CH: next ring
        mov     dword [xh_hadd], 1      ; add flags: the slot context
.p1:    mov     al, [hid_count]
        add     al, [hid_new]
        mov     dx, di
        cmp     dl, al
        jae     .p1e
        cmp     ch, 4
        jae     .p1n
        mov     [hidf_ring+di], ch
        inc     ch
        mov     al, [hidf_ep+di]
        and     al, 0Fh
        shl     al, 1
        inc     al
        mov     [hidf_dci+di], al
        cmp     al, cl
        jbe     .nmax
        mov     cl, al
.nmax:  push    cx
        mov     cl, al
        mov     edx, 1
        shl     edx, cl
        or      [xh_hadd], edx
        pop     cx
.p1n:   inc     di
        jmp     .p1
.p1e:   mov     ch, cl                  ; context entries: the highest DCI
        call    xh_inslot
        mov     ax, XH_INCTX
        call    xa
        mov     eax, [xh_hadd]
        mov     [di+4], eax
        movzx   di, byte [hid_count]
.p2:    mov     al, [hid_count]
        add     al, [hid_new]
        mov     dx, di
        cmp     dl, al
        jae     .p2e
        cmp     byte [hidf_ring+di], 0
        je      .p2n
        push    di
        mov     bx, di
        mov     dl, [hidf_dci+bx]
        mov     dh, 7                   ; interrupt IN
        add     bx, bx
        mov     ax, [hidf_mps+bx]
        shr     bx, 1
        mov     cx, si
        shl     cx, 2
        add     cl, [hidf_ring+bx]
        push    bx
        call    xh_inep
        pop     bx
        movzx   ax, byte [hidf_dev+bx]  ; interval: 2^n x 125 us
        push    bx
        mov     bx, ax
        mov     al, [usbd_speed+bx]
        pop     bx
        mov     dl, 3                   ; full / low speed: 1 ms
        cmp     al, 2
        jb      .iv
        mov     dl, [hidf_ival+bx]      ; high / super speed: bInterval - 1
        dec     dl
        cmp     dl, 15
        jbe     .iv
        mov     dl, 3
.iv:    movzx   eax, dl
        shl     eax, 16
        mov     [di], eax
        mov     eax, [di+4]             ; max payload per interval: one
        shr     eax, 16                 ; packet; average TRB length too
        mov     edx, eax
        shl     edx, 16
        or      eax, edx
        mov     [di+16], eax
        pop     di
.p2n:   inc     di
        jmp     .p2
.p2e:   call    xh_clr_trb
        mov     ax, XH_INCTX
        call    xa
        mov     [xh_trb], eax
        mov     eax, XT_CONFIG_EP
        call    xh_slotcmd
        cmp     al, XC_SUCCESS
        je      .ok
        movzx   di, byte [hid_count]    ; failed: no pipes for these
        mov     cl, [hid_new]
        xor     ch, ch
        jcxz    .ok
.clr:   mov     byte [hidf_ring+di], 0
        inc     di
        loop    .clr
.ok:    popa
.ret:   ret

xh_hadd         dd      0
