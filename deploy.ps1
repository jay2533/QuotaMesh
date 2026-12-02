# Copy the project from a Windows laptop to the Khoury cluster: tar it up
# (without .git, objects and CSVs), scp it to a Khoury machine, unpack it into
# ~/<Dest> (your home directory is shared by all Khoury Linux machines), and
# strip any CRLF line endings from the configs.
#
#   .\deploy.ps1 -User <your-username> [-Server login.khoury.northeastern.edu] [-Dest QuotaMesh]
#
# Graders do not need this: use the submission zip and INSTALL_KHOURY.md.
param(
	[Parameter(Mandatory = $true)][string]$User,
	[string]$Server = "login.khoury.northeastern.edu",
	[string]$Dest = "QuotaMesh"	# relative to your home directory on the cluster
)
Set-Location $PSScriptRoot
$tar = Join-Path (Split-Path $PSScriptRoot -Parent) "qm.tar"
tar -cf $tar --exclude=.git --exclude=*.o --exclude=*.csv .
scp $tar "${User}@${Server}:~/qm.tar"
ssh "${User}@${Server}" "mkdir -p ~/$Dest && tar -xf ~/qm.tar -C ~/$Dest && sed -i 's/\r$//' ~/$Dest/configs/*.txt"
