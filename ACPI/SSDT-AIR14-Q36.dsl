// Air14 IRP8: Darwin-only EC _Q36 fix.
// DSDT H_EC._Q36 reads ^^^^AWAC.HOR/MIN/SEC from OperationRegion (RTCM, SystemCMOS, 0, 0x3F),
// which has no SystemCMOS handler on macOS and throws AE_NOT_EXIST after wake.
// Skip the SystemCMOS read on Darwin; call untouched XQ36() on other OSes.
DefinitionBlock ("", "SSDT", 2, "AIR14", "Q36FIX", 0x00001000)
{
    External (\_SB.PC00.LPCB.H_EC, DeviceObj)
    External (\_SB.PC00.LPCB.H_EC.XQ36, MethodObj)
    External (\P8XH, MethodObj)

    Scope (\_SB.PC00.LPCB.H_EC)
    {
        Method (_Q36, 0, NotSerialized)
        {
            If (_OSI ("Darwin"))
            {
                \P8XH (Zero, 0x36)
                Return ()
            }

            XQ36 ()
        }
    }
}
