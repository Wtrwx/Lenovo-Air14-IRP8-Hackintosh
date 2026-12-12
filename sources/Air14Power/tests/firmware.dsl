// ACPICA fixture for the two Air14 SSDTs. All firmware I/O is simulated.
DefinitionBlock ("", "DSDT", 2, "AIR14", "PWRTEST", 1)
{
    External (\_SB.PC00.LPCB.H_EC.BAT0._BST, MethodObj)
    External (\_SB.PC00.LPCB.H_EC.BAT0.CBIS, MethodObj)
    External (\_SB.PC00.LPCB.H_EC.BAT0.CBSS, MethodObj)
    External (\_SB.PC00.LPCB.H_EC.ABPK, MethodObj)
    External (\_SB.PC00.LPCB.H_EC.VPC0.A4PW._STA, MethodObj)
    External (\_SB.PC00.LPCB.H_EC.VPC0.A4PW.APRD, MethodObj)
    External (\_SB.PC00.LPCB.H_EC.VPC0.A4PW.APRF, MethodObj)
    External (\_SB.PC00.LPCB.H_EC.VPC0.A4PW.ACMD, MethodObj)

    OperationRegion (PTFR, SystemMemory, 0x200000, One)
    Field (PTFR, ByteAcc, NoLock, Preserve) { DPTF, 8 }

    Scope (\_SB)
    {
        Device (IETM)
        {
            Name (_HID, "INT3400")
            Name (DPTE, Zero)
        }
        Device (PC00)
        {
            Name (_HID, EisaId ("PNP0A08"))
            Device (TCPU)
            {
                Name (_ADR, 0x00040000)
                Name (NPCC, Package () { 0 })
            }
            Device (LPCB)
            {
                Name (_ADR, 0x001F0000)
                Device (H_EC)
                {
                    Name (_HID, EisaId ("PNP0C09"))
                    Name (ECAV, One)
                    Mutex (ECMT, 0)
                    OperationRegion (SMA2, SystemMemory, 0x123800, One)
                    Field (SMA2, ByteAcc, NoLock, Preserve) { CMDB, 8 }
                    OperationRegion (ERAM, SystemMemory, 0x123400, 0xFF)
                    Field (ERAM, ByteAcc, NoLock, Preserve)
                    {
                        Offset (0x15),
                        , 5, ITSM, 3,
                        Offset (0x80),
                        ACIN, 1, BTIN, 1, BTST, 3, , 1, PWRV, 2,
                        Offset (0x84),
                        BTDC, 16,
                        Offset (0x88),
                        BTFC, 16,
                        Offset (0x8C),
                        BTCT, 16, BTPR, 16, BTVT, 16, RSOC, 8,
                        Offset (0x95),
                        BTCC, 16,
                        Offset (0x9C),
                        BTTM, 16
                    }
                    Device (BAT0)
                    {
                        Name (_HID, EisaId ("PNP0C0A"))
                        Name (BPKG, Package () { 1, 0, 40000, 16400 })
                        Method (XBST, 0, Serialized)
                        {
                            Return (BPKG)
                        }
                    }
                    Device (VPC0)
                    {
                        Name (_HID, "VPC2004")
                        Name (VERS, 0x50000101)
                        Name (CAPS, 0x08000001)
                        Name (MODE, 0x1F001)
                        Name (BATM, 0)
                        Name (WRIT, 0)
                        Name (DROP, 0)
                        Name (DERR, 0)
                        Name (BERR, 0)
                        Name (BUSY, 0)
                        Name (DLAY, 0)
                        Name (PLAG, 0)
                        Name (OFLG, 0)
                        Name (EARL, 0)

                        Method (DYTC, 1, Serialized)
                        {
                            Switch (ToInteger (Arg0))
                            {
                                Case (0) { Return (VERS) }
                                Case (2) { Return (MODE) }
                                Case (3) { Return (CAPS) }
                                Case (0x13B001)
                                {
                                    WRIT++
                                    If (DERR) { Return (6) }
                                    If (!DROP)
                                    {
                                        MODE = 0x08013B01
                                        ITSM = 2
                                        If (BUSY) { CMDB = 0x60 }
                                    }
                                    Return (One)
                                }
                                Case (0x1FF)
                                {
                                    WRIT++
                                    If (!DROP)
                                    {
                                        MODE = 0x1F001
                                        ITSM = One
                                    }
                                    Return (One)
                                }
                                Case (0x12B001)
                                {
                                    WRIT++
                                    If (DERR) { Return (6) }
                                    If (!DROP)
                                    {
                                        MODE = 0x08012B01
                                        ITSM = 4
                                    }
                                    Return (One)
                                }
                            }
                            Return (6)
                        }
                        Method (GBMD, 0, Serialized)
                        {
                            If (PLAG)
                            {
                                If (OFLG)
                                {
                                    BATM |= 0x20
                                    OFLG = Zero
                                }
                                PLAG--
                                If (!PLAG) { BATM |= 4 }
                            }
                            Return (BATM)
                        }
                        Method (SBMC, 1, Serialized)
                        {
                            WRIT++
                            If (PLAG) { EARL++ }
                            If (Arg0 == BERR) { Return (One) }
                            If (Arg0 == 3) { BATM |= 0x20 }
                            If (Arg0 == 5) { BATM &= ~0x20 }
                            If (Arg0 == 7)
                            {
                                If (DLAY)
                                {
                                    PLAG = DLAY
                                }
                                Else { BATM |= 4 }
                            }
                            If (Arg0 == 8) { BATM &= ~4 }
                            Return (Zero)
                        }
                    }
                }
            }
        }
    }

    Scope (\_SB.PC00.LPCB.H_EC)
    {
        Method (TCHG, 0, Serialized)
        {
            ^VPC0.BATM = Zero
            ^VPC0.DLAY = 5
            If (^VPC0.A4PW.ACMD (2) != 3) { Return (101) }
            If (^VPC0.GBMD () != 4) { Return (102) }

            ^VPC0.BATM = 0x20
            If (^VPC0.A4PW.ACMD (2) != 3) { Return (103) }
            If (^VPC0.GBMD () != 0x20) { Return (104) }

            ^VPC0.BATM = Zero
            ^VPC0.DLAY = 2
            ^VPC0.OFLG = One
            ^VPC0.EARL = Zero
            If (^VPC0.A4PW.ACMD (2) != Zero || ^VPC0.GBMD () != 4 || ^VPC0.EARL)
            {
                Return (105)
            }
            ^VPC0.DLAY = Zero
            Return (Zero)
        }

        Method (TFLO, 0, Serialized)
        {
            BTIN = One
            BTCT = 0xFD44
            BTVT = 16400
            BTPR = 4000
            Local0 = Package () {
                Package () { 1, 1, 1, 1, 5, 5, 5, 5 },
                Package () { 0, 2, 1, 0, 4, 6, 5, 4 }
            }
            Local1 = Package () { 0x54, 0x66 }
            Local2 = Zero
            While (Local2 < 2)
            {
                ACIN = Local2
                Local3 = Zero
                Local4 = DerefOf (Local0 [Local2])
                While (Local3 < 8)
                {
                    BTST = Local3
                    Local5 = ^BAT0._BST ()
                    If (DerefOf (Local5 [0]) != DerefOf (Local4 [Local3]))
                    {
                        Return (0x100 + (Local2 << 3) + Local3)
                    }
                    Local6 = Zero
                    If (DerefOf (Local1 [Local2]) & (One << Local3)) { Local6 = 11480 }
                    If (DerefOf (Local5 [1]) != Local6)
                    {
                        Return (0x200 + (Local2 << 3) + Local3)
                    }
                    Local3++
                }
                Local2++
            }
            Return (Zero)
        }

        Method (TNON, 0, Serialized)
        {
            ^BAT0.BPKG [1] = (0xF900 * 16400) / 1000
            If (DerefOf (^BAT0._BST () [1]) != DerefOf (^BAT0.BPKG [1])) { Return (1) }
            If (^VPC0.A4PW._STA () != Zero) { Return (2) }
            If (^VPC0.A4PW.APRF (1) != One) { Return (3) }
            If (^VPC0.A4PW.ACMD (1) != One || ^VPC0.WRIT != Zero) { Return (4) }
            If (DerefOf (^BAT0.CBIS () [0]) != Zero) { Return (5) }
            Return (Zero)
        }

        Method (TDAR, 0, Serialized)
        {
            If (^VPC0.A4PW._STA () != 0x0F) { Return (1) }
            BTIN = One
            BTST = 2
            BTCT = 0xF900
            BTVT = 16400
            BTTM = 3081
            BTPR = 4000
            BTFC = 5200
            BTDC = 6700
            BTCC = 332
            RSOC = 76
            ITSM = One
            PWRV = 3
            \DPTF = One
            Local0 = ^VPC0.A4PW.APRD ()
            If (DerefOf (Local0 [4]) != 0x08000001 || DerefOf (Local0 [5]) != One ||
                DerefOf (Local0 [6]) != One || DerefOf (Local0 [7]) != Zero) { Return (27) }
            Local0 = DerefOf (Local0 [3])
            If (DerefOf (Local0 [1]) != One || DerefOf (Local0 [3]) != 0xF900 ||
                DerefOf (Local0 [4]) != 16400 || DerefOf (Local0 [6]) != 76 ||
                DerefOf (Local0 [10]) != 332) { Return (2) }
            If (DerefOf (Local0 [0]) != Zero || DerefOf (Local0 [2]) != 2 ||
                DerefOf (Local0 [8]) != 52000 || DerefOf (Local0 [9]) != 67000 ||
                DerefOf (Local0 [11]) != One) { Return (31) }

            Local0 = ABPK (One)
            If (DerefOf (Local0 [3]) != 0xF900 || DerefOf (Local0 [7]) != 40000 ||
                DerefOf (Local0 [5]) != Ones || DerefOf (Local0 [8]) != Ones ||
                DerefOf (Local0 [11]) != Ones) { Return (32) }
            Local0 = ABPK (2)
            If (DerefOf (Local0 [5]) != 3081 || DerefOf (Local0 [6]) != 76 ||
                DerefOf (Local0 [3]) != Ones || DerefOf (Local0 [7]) != Ones ||
                DerefOf (Local0 [10]) != Ones) { Return (33) }

            Local0 = ^BAT0._BST ()
            If (DerefOf (Local0 [1]) != (0x700 * 16400) / 1000 ||
                DerefOf (Local0 [0]) != One || DerefOf (Local0 [2]) != 40000 ||
                DerefOf (Local0 [3]) != 16400) { Return (3) }
            BTCT = 0x700
            If (DerefOf (^BAT0._BST () [1]) != (0x700 * 16400) / 1000) { Return (4) }
            BTST = 6
            If (DerefOf (^BAT0._BST () [0]) != 5) { Return (5) }
            BTST = 4
            If (DerefOf (^BAT0._BST () [0]) != 5) { Return (25) }
            ACIN = One
            If (DerefOf (^BAT0._BST () [0]) != 4) { Return (26) }
            BTST = 5
            If (DerefOf (^BAT0._BST () [0]) != 6) { Return (6) }
            BTST = 0
            BTCT = 0
            Local0 = ^BAT0._BST ()
            If (DerefOf (Local0 [0]) || DerefOf (Local0 [1])) { Return (7) }
            ECAV = Zero
            If (DerefOf (^BAT0._BST () [1]) != DerefOf (^BAT0.BPKG [1])) { Return (8) }
            If (^BAT0.CBSS () != Zero) { Return (9) }
            ECAV = One
            If (DerefOf (^BAT0.CBIS () [0]) != 0x00090000) { Return (10) }
            Local0 = ^BAT0.CBSS ()
            If (DerefOf (Local0 [0]) != 3081 || DerefOf (Local0 [3]) != 76) { Return (11) }
            BTTM = 0xFFFF
            If (^BAT0.CBSS () != Zero) { Return (12) }
            BTIN = Zero
            Local0 = ABPK (7)
            If (DerefOf (Local0 [0]) != One || DerefOf (Local0 [1]) != Zero ||
                DerefOf (Local0 [2]) != Ones || DerefOf (Local0 [6]) != Ones ||
                DerefOf (Local0 [10]) != Ones) { Return (34) }
            If (DerefOf (^BAT0._BST () [1]) != DerefOf (^BAT0.BPKG [1])) { Return (35) }
            BTIN = One

            ^VPC0.VERS = 0x40000101
            If (^VPC0.A4PW.APRF (0) != Zero || ^VPC0.WRIT != Zero) { Return (28) }
            ^VPC0.VERS = 0x50000101
            ^VPC0.CAPS = One
            If (^VPC0.A4PW.APRF (1) != Zero || ^VPC0.MODE != 0x08013B01 || ITSM != 2) { Return (13) }
            If (^VPC0.A4PW.APRF (1) != Zero || ^VPC0.WRIT != One) { Return (14) }
            ^VPC0.MODE |= 0x02000000
            If (^VPC0.A4PW.APRF (0) != One || ^VPC0.WRIT != One) { Return (29) }
            ^VPC0.MODE &= ~0x02000000
            If (^VPC0.A4PW.APRF (0) != Zero || ^VPC0.MODE != 0x1F001 || ITSM != One) { Return (15) }
            If (^VPC0.A4PW.APRF (2) != Zero || ^VPC0.MODE != 0x08012B01 || ITSM != 4) { Return (16) }
            ^VPC0.DERR = One
            If (^VPC0.A4PW.APRF (1) != 0x106 || ITSM != 4) { Return (30) }
            ^VPC0.DERR = Zero
            ^VPC0.DROP = One
            If (^VPC0.A4PW.APRF (1) != 2) { Return (17) }
            ^VPC0.DROP = Zero
            Local0 = ^VPC0.WRIT
            CMDB = 0x71
            If (^VPC0.A4PW.APRF (1) != 0x271 || ^VPC0.WRIT != Local0) { Return (36) }
            CMDB = Zero
            ^VPC0.BUSY = One
            If (^VPC0.A4PW.APRF (1) != 0x260 || ITSM != 2 || ^VPC0.MODE != 0x08013B01)
            {
                Return (37)
            }
            Local0 = ^VPC0.WRIT
            If (^VPC0.A4PW.APRF (1) != 0x260 || ^VPC0.WRIT != Local0) { Return (38) }
            CMDB = Zero
            ^VPC0.BUSY = Zero
            If (^VPC0.A4PW.APRF (1) != Zero || ^VPC0.WRIT != Local0) { Return (39) }

            If (^VPC0.A4PW.ACMD (1) != Zero || ^VPC0.BATM != 0x20) { Return (18) }
            ^VPC0.BERR = 7
            If (^VPC0.A4PW.ACMD (2) != 2 || ^VPC0.BATM != 0x20) { Return (19) }
            ^VPC0.BERR = Zero
            If (^VPC0.A4PW.ACMD (2) != Zero || ^VPC0.BATM != 4) { Return (20) }
            If (^VPC0.A4PW.ACMD (0) != Zero || ^VPC0.BATM != Zero) { Return (21) }
            Local0 = ^VPC0.WRIT
            If (^VPC0.A4PW.ACMD (0) != Zero || ^VPC0.WRIT != Local0) { Return (22) }
            ^VPC0.BATM = 0xFF
            ^VPC0.VERS = 0x40000101
            If (^VPC0.A4PW.APRF (0) != One) { Return (23) }
            If (^VPC0.A4PW.ACMD (1) != One || ^VPC0.WRIT != Local0) { Return (24) }
            Return (Zero)
        }
    }
}
