// Air14 IRP8 / SYNA2BA6: Darwin-only GPIO interrupt mode for TPD0.
// DSDT TPD0._INI runs SRXO(TPIT, 1) when OSYS < 0x07DC (Darwin has OSYS=0x03E8),
// setting PADCFG0[28] (RXRAW1=1) which forces the pad RX state HIGH and blocks
// ActiveLow GPIO interrupts. Clear RXRAW1, ensure host GPIO ownership (SHPO),
// and return I2CM + SBFG (GpioInt). Other OSes call untouched XCRS().
DefinitionBlock ("", "SSDT", 2, "AIR14", "I2CTPD0", 0x00000002)
{
    External (\_SB.PC00.I2CM, MethodObj)    // 3 Arguments
    External (\_SB.PC00.I2C0, DeviceObj)
    External (\_SB.PC00.I2C0.I2CX, IntObj)
    External (\_SB.PC00.I2C0.TPD0, DeviceObj)
    External (\_SB.PC00.I2C0.TPD0.BADR, FieldUnitObj)
    External (\_SB.PC00.I2C0.TPD0.SBFG, BuffObj)
    External (\_SB.PC00.I2C0.TPD0.SPED, FieldUnitObj)
    External (\_SB.PC00.I2C0.TPD0.XCRS, MethodObj)    // 0 Arguments
    External (\_SB.SHPO, MethodObj)    // 2 Arguments
    External (\_SB.SRXO, MethodObj)    // 2 Arguments
    External (\TPIT, FieldUnitObj)

    Scope (\_SB.PC00.I2C0.TPD0)
    {
        Method (_CRS, 0, Serialized)
        {
            If (_OSI ("Darwin"))
            {
                \_SB.SRXO (\TPIT, Zero)
                \_SB.SHPO (\TPIT, One)
                Return (ConcatenateResTemplate (\_SB.PC00.I2CM (\_SB.PC00.I2C0.I2CX, BADR, SPED), SBFG))
            }

            Return (XCRS ())
        }
    }
}
