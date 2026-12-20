# RETIRED: this legacy script changed the system clock, modified the machine
# Root certificate store, and overwrote its input driver. It is intentionally
# disabled. The original has been preserved outside the workspace at:
# %LOCALAPPDATA%\Temp\opencode\sign_kingteller.ps1.legacy-backup
#
# Use Assinatura Drivers\Sign-Driver-Operator.ps1 only with a currently valid,
# authorized code-signing certificate. That script signs a separate copy and
# never changes the clock, certificate stores, services, or the unsigned input.
throw 'Legacy signer disabled. Review SIGN_ME.txt and use Sign-Driver-Operator.ps1.'
