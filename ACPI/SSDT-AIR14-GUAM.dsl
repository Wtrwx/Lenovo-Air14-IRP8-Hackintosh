DefinitionBlock ("", "SSDT", 2, "AIR14", "GUAMFIX", 0x00001000)
{
    External (\XUAM, MethodObj)
    External (\GLCK, IntObj)
    External (\UAMS, IntObj)
    External (\PSCP, FieldUnitObj)
    External (\PLCS, FieldUnitObj)
    External (\P8XH, MethodObj)
    External (\SPNT, MethodObj)
    External (\BPNT, MethodObj)
    External (\RPL1, MethodObj)
    External (\P_CS, MethodObj)
    External (\_SB_.CPPC, IntObj)
    External (\_SB_.PR00._PPC, UnknownObj)
    External (\_SB_.PC00.LPCB.H_EC.ECMD, MethodObj)

    Method (GUAM, 1, Serialized)
    {
        If (!_OSI ("Darwin"))
        {
            Return (\XUAM (Arg0))
        }

        If ((ToInteger (Arg0) == Zero))
        {
            If ((\GLCK == One))
            {
                \GLCK = Zero
                \P8XH (Zero, 0xE1)
                \P8XH (One, 0xAB)
                \_SB.PC00.LPCB.H_EC.ECMD (0x5E)
                If (\PSCP)
                {
                    If (CondRefOf (\_SB.PR00._PPC))
                    {
                        If (CondRefOf (\_SB.CPPC))
                        {
                            \_SB.CPPC = Zero
                        }

                        If (CondRefOf (\SPNT))
                        {
                            \SPNT ()
                        }

                        \BPNT ()
                    }
                }

                If (\PLCS)
                {
                    \RPL1 ()
                }
            }

            \UAMS = Zero
            \P_CS ()
            Return (Zero)
        }

        Return (\XUAM (Arg0))
    }
}
