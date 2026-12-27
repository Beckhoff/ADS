#######################
ads, adstool, tcadstool
#######################
Command line tool to access TwinCAT systems via ADS


SYNOPSIS
========
| adstool <target[:port]> [OPTIONS...] <command> [CMD_OPTIONS...] [<command_parameter>...]


DESCRIPTION
===========
`adstool` is a command line tool to access TwinCAT via ADS. Two versions of the
tool exist. `adstool` is based on the open source AdsLib https://github.com/beckhoff/ads
and referenced as "standalone mode", which means it works without a TwinCAT
router on the host system. `tcadstool` is only available on systems with a
local TwinCAT router e.g. TC/BSD or Windows.

The <target> can be AmsNetId, hostname or ip address of the target TwinCAT
system. <port> is optional, its default depends on the <command>.

OPTIONS
=======

--connect-timeout=<ms>
""""""""""""""""""""""
Give up connecting to --gw or --tls-gw after <ms> milliseconds, by default after 20000 ms.
The operating system might give up earlier on its own. tcadstool ignores this
option, because the TwinCAT router manages its connections itself.

--gw=<hostname>
"""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
Hostname or IP address of your AmsNetId target (mandatory in standalone mode)

--help
""""""
Show some basic help on stdout.

--localams=<netid>
"""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
Specify your own AmsNetId (by default derived from local IP + ".1.1")

--log-level=<verbosity>
"""""""""""""""""""""""
Messages will be shown if their own level is equal or less to verbosity.

= ======= =============================================================
0 verbose Show all messages, even if they are only useful to developers
1 info    (DEFAULT) Show everything, but the verbose stuff
2 warn    Don't show informational messages, just warnings and errors
3 error   Don't care about warnigs, show errors only
4 silent  Stay silent, don't log anything
= ======= =============================================================

--retry=<retries>
"""""""""""""""""
Number of attemps to retry the entire command.

--tls-ca=<file>
"""""""""""""""
Use certificates signed by a shared CA, instead of self-signed ones. <file>
contains the certificates of that CA as PEM, which have to have signed the
certificate of --tls-gw. As the CA identifies the target and authorizes us,
--tls-fingerprint and --tls-credentials don't apply.

--tls-cert=<file>
"""""""""""""""""
Your certificate and its private key as PEM, both in one file.
Instead of a file, it takes an OpenSSL store URI, e.g. `pkcs11:token=...` for a
YubiKey or another token. The key can stay in hardware, adstool loads the
OpenSSL provider it needs, which only has to be installed:

- `pkcs11:...` uses pkcs11-provider
- `handle:...`, `object:...` and PEM files with a "TSS2 PRIVATE KEY" use
  tpm2-openssl

adstool doesn't prompt for a PIN, it has to come from the URI.

--tls-credentials=<file>
""""""""""""""""""""""""
Ask --tls-gw to add a route for --tls-cert, authorized by the credentials of a
user on the target. Later connections with that certificate don't need them
anymore. Like the credentials file of mount.cifs, <file> contains lines of
`key=value`, empty lines and lines starting with `#` are ignored:

.. code-block:: shell

	username=Administrator
	password=1

Unlike command line options, other users can't see the credentials in the
process list. Protect the file like the password itself, adstool warns, if
others can access it. To read the credentials from stdin, use
`--tls-credentials=/dev/stdin`, except with commands, which read their data
from stdin.

--tls-fingerprint=<sha256>
""""""""""""""""""""""""""
The SHA-256 fingerprint of the certificate of --tls-gw, which identifies it,
see command `fingerprint`. Upper and lower case hex digits work, optionally
separated by ':'.

--tls-gw=<hostname>
"""""""""""""""""""
Like --gw, but with Secure ADS: ADS over TLS 1.2 or 1.3, whichever the target
speaks, to TCP port 8016, instead of plain ADS to TCP port 48898. To use
another port, append it like --tls-gw=192.168.0.231:8017. Needs --tls-cert and
--tls-fingerprint or --tls-ca. tcadstool ignores it, because the TwinCAT router
manages its connections itself.

--version
"""""""""
Show version on stdout

SECURE ADS
==========
Out of the box, TwinCAT 3.1.4024 or newer offers Secure ADS with self-signed
certificates. Create one for adstool, with its private key in the same file:

.. code-block:: shell

	$ openssl req -x509 -newkey rsa:2048 -nodes -days 3650 -subj "/CN=$(hostname)" -keyout adstool.pem -out adstool.pem

On first contact, let the target add a route for it with the credentials of
its Administrator, see --tls-credentials. Afterwards, the certificate is
enough:

.. code-block:: shell

	$ adstool 192.168.0.231 netid
	192.168.0.231.1.1
	$ adstool 192.168.0.231 fingerprint
	a4cf53b85f33d921fea9d1011a3bcc36e61f07a037affe01176e743a2fa064aa
	$ credentials="$(mktemp)"
	$ printf 'username=Administrator\npassword=1\n' > "${credentials}"
	$ adstool 192.168.0.231.1.1 --tls-gw=192.168.0.231 --tls-cert=adstool.pem --tls-fingerprint=a4cf53b85f33d921fea9d1011a3bcc36e61f07a037affe01176e743a2fa064aa --tls-credentials="${credentials}" state
	$ rm "${credentials}"
	$ adstool 192.168.0.231.1.1 --tls-gw=192.168.0.231 --tls-cert=adstool.pem --tls-fingerprint=a4cf53b85f33d921fea9d1011a3bcc36e61f07a037affe01176e743a2fa064aa state

.. warning::
	The command `fingerprint` reads the fingerprint over the network without
	any protection. Before you trust it, verify it through a trusted channel,
	e.g. on the target itself.

To keep the private key in a TPM, create it with tpm2-openssl. The key never
leaves the TPM, adstool.pem only contains a "TSS2 PRIVATE KEY", which only that
TPM can use. Otherwise, nothing changes:

.. code-block:: shell

	$ openssl req -provider tpm2 -provider default -x509 -newkey rsa:2048 -nodes -days 3650 -subj "/CN=$(hostname)" -keyout adstool.pem -out adstool.pem

Targets set up for certificates of a shared CA need neither a fingerprint nor
credentials:

.. code-block:: shell

	$ adstool 192.168.0.231.1.1 --tls-gw=192.168.0.231 --tls-cert=adstool.pem --tls-ca=ca.pem state

To get such a certificate, create a key and a certificate request for it, let
the CA sign the request and put the certificate and the key into one file:

.. code-block:: shell

	$ openssl req -new -newkey rsa:2048 -nodes -subj "/CN=$(hostname)" -keyout key.pem -out adstool.csr
	$ openssl x509 -req -in adstool.csr -CA ca.pem -CAkey ca.key -days 3650 -out cert.pem
	$ cat cert.pem key.pem > adstool.pem

The CA only needs the request, so the key can stay in a TPM for this, too.
Create the key and the request with tpm2-openssl, the CA signs it like any
other:

.. code-block:: shell

	$ openssl req -provider tpm2 -provider default -new -newkey rsa:2048 -subj "/CN=$(hostname)" -keyout key.pem -out adstool.csr

COMMANDS
===========

addroute --addr=<hostname> --netid=<netid> --password=<password> [--username=Administrator] [--routename=<hostname>]
""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
Add an ADS route to a remote TwinCAT system. `--username` and `--routename` are
optional. By default "Administrator" user is selected and the value of `--addr`
parameter is used as the name of the route.

dc-diag <activate|deactivate|clear|print>
"""""""""""""""""""""""""""""""""""""""""
Manage the state of the Distributed Clock Diagnosis for a given EtherCAT Master.
To get the NetId of the EtherCAT Master use the 'ecat list-masters' command.

ecat list-masters
"""""""""""""""""
Print a list of all active EtherCAT Masters and their respective AmsNetIds to
stdout.

ecat list-slaves
""""""""""""""""
Print the address and state of each slave configured for the EtherCAT Master
<target> to stdout. To get the NetId of the EtherCAT Master use the
'ecat list-masters' command.

file delete <path>
"""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
Delete a file from <path>.

file find [--maxdepth=<depth>] <path>
"""""""""""""""""""""""""""""""""""""
Find files the given path.

file read <path>
"""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
Dump content of the file from <path> to stdout

file rename [--overwrite] <source> <destination>
"""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
Rename or move a file from <source> to <destination>. Pass '--overwrite' to
replace an already existing destination file.

file write [--append] <path>
"""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
Read data from stdin write to the file at <path>. File content will be
overwritten unless '--append' is specified.

fingerprint
"""""""""""
Read the SHA-256 fingerprint of the certificate a remote TwinCAT router uses for
Secure ADS. --tls-fingerprint needs it to identify the router.

license onlineinfo
""""""""""""""""""
Show active licenses on device.

license platformid
"""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
Read platform id from device.

license systemid
"""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
Read system id from device.

license volumeno
""""""""""""""""
Read volume license number from device.

netid
"""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
Read the AmsNetId from a remote TwinCAT router

pciscan <pci_id>
"""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
Show PCI devices with <pci_id>

plc read-symbol <name>
""""""""""""""""""""""
Read the value of the symbol described by <name> and print it to stdout.

plc write-symbol <name> <value>
"""""""""""""""""""""""""""""""
Write the <value> to the symbol described by <name>.

plc show-symbols
""""""""""""""""
Print information about all PLC symbols to stdout in JSON format.

raw [--read=<number_of_bytes>] <IndexGroup> <IndexOffset>
"""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
This command gives low level access to:
	- AdsSyncReadReqEx2()
	- AdsSyncReadWriteReqEx2()
	- AdsSyncWriteReqEx()

Read/write binary data at every offset with every length. Data
to write is provided through stdin. Length of the data to write
is determined through the number of bytes provided. If --read
is not provided, the underlying method used will be pure write
request (AdsSyncWriteReqEx()). If no data is provided on stdin,
--read is mandatory and a pure read request (AdsSyncReadReqEx2())
is send. If both, data through stdin and --read, are available,
a readwrite request will be send (AdsSyncReadWriteReqEx2()).
``--read`` is a maximum; stdout contains only the bytes returned by the target.

registry export <key>
"""""""""""""""""""""
Export registry key to stdout.

registry import
"""""""""""""""
Import registry from stdin.

rtime read-latency
"""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
Read latency information from rtime and print it to stdout.

rtime reset-latency
"""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
Read and reset latency information from rtime and print it to stdout.

rtime set-shared-cores <num_shared_cores>
"""""""""""""""""""""""""""""""""""""""""
Configure the number of shared cores. All remaining cores will be isolated.
To configure all cores as shared use 0xffffffff for num_shared_cores.
If the requested core configuration is already active on the device the tool
will return ADSERR_DEVICE_EXISTS -> 1807 mod 256 -> 15. And the text:
"Requested shared core configuration already active, no change applied.

startprocess [--directory=<directory>] [--hidden] <application> [<commandline>]
"""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
Starts a new process <application> on the target device, optionally using the
specified <commandline> and a different starting <directory>. For Windows
targets, the --hidden flag can be used to hide the application window.

state [<value>]
"""""""""""""""
Without a value, print the current ADS state of the device as a decimal number
(default port 10000). With one value, request that state. Use a decimal ADS
state number or the uppercase name ``CONFIG`` (15), ``RUN`` (5) or ``STOP`` (6).
ADS states are documented here:

https://infosys.beckhoff.com/english.php?content=../content/1033/tc3_adsdll2/117556747.html

state --compare <value> [<other>]
"""""""""""""""""""""""""""""""""
Read the state once and exit 0 if it matches either value, or nonzero if
neither matches. This form never writes. Use ``--retry`` to wait for a match.

sysserv reconfig [--timeout=<seconds>]
"""""""""""""""""""""""""""""""""""""""""
Trigger a reconfiguration of the target and wait until it finished. Triggering a
reconfiguration was already possible before by setting the ADS state to RECONFIG
(e.g. 'state 16'), but it was hard to tell when the reconfiguration had actually
completed. This command triggers the reconfiguration and then waits until the
target has restarted into config mode, so a successful return reliably indicates
completion. By default it waits up to 30 seconds, use --timeout to change that
limit.

sysserv startup-state [<state>]
"""""""""""""""""""""""""""""""
Without an argument, print the stored TwinCAT startup state as a decimal number.
With one argument, set the state for the next OS startup: ``CONFIG`` (15),
``RUN`` (5) or ``STOP`` (6), by name or number. The command uses the System
Service (default port 10000). Writing the setting leaves the running state
unchanged. If the setting cannot be read, the command reports an error.

var --type=<DATATYPE> <variable name> [<value>]
"""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""""
This command gives low level access to:
Reads/Write from/to a given PLC variable.
If value is not set, a read operation will be executed. Otherwise 'value' will
be written to the variable.

On read, the content of a given PLC variable is written to stdout. Format of the
output depends on DATATYPE.

On write, <value> is written to the given PLC variable in an appropriate manner for
that datatype. For strings, <value> will be written as-is. For integers
value will be interpreted as decimal unless it starts with "0x". In that
case it will be interpreted as hex.

DATATYPE

====== ===========================
BOOL   default output as decimal
BYTE   default output as decimal
WORD   default output as decimal
DWORD  default output as decimal
LWORD  default output as decimal
STRING default output as raw bytes
====== ===========================

EXAMPLES
========

addroute with TLS
"""""""""""""""""
Create a self-signed certificate for adstool, with its private key in the same
file. Protect it like a password, anyone with this file can use the route:

.. code-block:: shell

	$ (umask 077 && openssl req -x509 -newkey rsa:2048 -nodes -days 3650 -subj "/CN=$(hostname)" -keyout adstool.pem -out adstool.pem)

Read the AmsNetId and the fingerprint of the target. Both come over the network
without any protection, compare them with the ones shown on the target, before
you trust them:

.. code-block:: shell

	$ adstool 192.168.0.231 netid
	192.168.0.231.1.1
	$ adstool 192.168.0.231 fingerprint
	a4cf53b85f33d921fea9d1011a3bcc36e61f07a037affe01176e743a2fa064aa

Let the target add a route for the certificate, authorized by the credentials
of its Administrator. Any command does, `state` shows the route works. The
credentials are only needed this once, so delete them afterwards:

.. code-block:: shell

	$ credentials="$(mktemp)"
	$ printf 'username=Administrator\npassword=1\n' > "${credentials}"
	$ adstool 192.168.0.231.1.1 --tls-gw=192.168.0.231 --tls-cert=adstool.pem --tls-fingerprint=a4cf53b85f33d921fea9d1011a3bcc36e61f07a037affe01176e743a2fa064aa --tls-credentials="${credentials}" state
	5
	$ rm "${credentials}"

From now on, the certificate is enough:

.. code-block:: shell

	$ adstool 192.168.0.231.1.1 --tls-gw=192.168.0.231 --tls-cert=adstool.pem --tls-fingerprint=a4cf53b85f33d921fea9d1011a3bcc36e61f07a037affe01176e743a2fa064aa state
	5

addroute with TLS and TPM
"""""""""""""""""""""""""
With tpm2-openssl, the private key can stay in the TPM. adstool.pem then only
contains a "TSS2 PRIVATE KEY", which is useless without that TPM. Create the
certificate with the tpm2 provider, everything else works like in "addroute
with TLS". Members of the group tss can use the TPM, so join it and log in
again:

.. code-block:: shell

	$ sudo apt-get install tpm2-openssl
	$ sudo usermod --append --groups tss "${USER}"
	$ openssl req -provider tpm2 -provider default -x509 -newkey rsa:2048 -nodes -days 3650 -subj "/CN=$(hostname)" -keyout adstool.pem -out adstool.pem
	$ adstool 192.168.0.231.1.1 --tls-gw=192.168.0.231 --tls-cert=adstool.pem --tls-fingerprint=a4cf53b85f33d921fea9d1011a3bcc36e61f07a037affe01176e743a2fa064aa --tls-credentials="${credentials}" state
	5

TLS with a CA signed certificate
""""""""""""""""""""""""""""""""
Targets set up for certificates of a shared CA accept every certificate signed
by it, there is no route to add. Create a key and a certificate request, let
the CA sign it and put the certificate and the key into one file. The CA
identifies the target, too, so neither a fingerprint nor credentials are
needed:

.. code-block:: shell

	# a directory only we can access, for the intermediate files
	$ tmp="$(mktemp -d)"
	# create a key and a certificate request for it
	$ openssl req -new -newkey rsa:2048 -nodes -subj "/CN=$(hostname)" -keyout "${tmp}/adstool.key" -out "${tmp}/adstool.csr"
	# let the CA sign the request, which gives us the certificate
	$ openssl x509 -req -in "${tmp}/adstool.csr" -CA ca.pem -CAkey ca.key -days 3650 -out "${tmp}/adstool.crt"
	# put the certificate and the key into one file for --tls-cert
	$ (umask 077 && cat "${tmp}/adstool.crt" "${tmp}/adstool.key" > adstool.pem)
	$ rm -r "${tmp}"
	# connect, the CA identifies the target and authorizes us
	$ adstool 192.168.0.231.1.1 --tls-gw=192.168.0.231 --tls-cert=adstool.pem --tls-ca=ca.pem state
	5

addroute
""""""""
Use Administrator account to add a route with the same name as destinations address

.. code-block:: shell

	$ adstool 192.168.0.231 addroute --addr=192.168.0.1 --netid=192.168.0.1.1.1 --password=1

Use 'guest' account to add a route with a selfdefined name

.. code-block:: shell

	$ adstool 192.168.0.231 addroute --addr=192.168.0.1 --netid=192.168.0.1.1.1 --password=1 --username=guest --routename=Testroute

dc-diag
"""""""
Activate the DC Diagnosis. To get accurate results, the TwinCAT System should
be in run mode.

.. code-block:: shell

	$ adstool 5.121.233.243.2.1 dc-diag activate

Deactivate the DC Diagnosis

.. code-block:: shell

	$ adstool 5.121.233.243.2.1 dc-diag deactivate

Reset the packet counts of the DC Diagnosis

.. code-block:: shell

	$ adstool 5.121.233.243.2.1 dc-diag clear

Print out the packet counts of the DC Diagnosis

.. code-block:: shell

	$ adstool 5.121.233.243.2.1 dc-diag print

ecat
""""
Show the state of all slaves, the third one is missing on the bus

.. code-block:: shell

	$ adstool 5.121.233.243.2.1 ecat list-slaves
	1001 | OP
	1002 | OP
	1003 | INIT NO_COMM

file
""""
Make a local backup of explorer.exe:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 file read 'C:\Windows\explorer.exe' > ./explorer.exe

Show content of a text file:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 file read 'C:\Temp\hello world.txt'
	Hello World!


Delete a file over ADS and check if it still exists

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 file delete 'C:\Temp\hello world.txt'
	$ adstool 5.24.37.144.1.1 file read 'C:\Temp\hello world.txt'
	$ echo \$?
	1804

Rename or move a file over ADS:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 file rename 'C:\Temp\old.txt' 'C:\Temp\new.txt'

Overwrite an existing destination file:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 file rename --overwrite 'C:\Temp\a.txt' 'C:\Temp\b.txt'

Write text directly into a file:

.. code-block:: shell

	$ printf 'Hello World!' | adstool 5.24.37.144.1.1 file write 'C:\Temp\hello world.txt'

Copy local file to remote:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 file write 'C:\Windows\explorer.exe' < ./explorer.exe

fingerprint
"""""""""""
Read the fingerprint of the certificate for Secure ADS:

.. code-block:: shell

	$ adstool 192.168.0.231 fingerprint
	a4cf53b85f33d921fea9d1011a3bcc36e61f07a037affe01176e743a2fa064aa

.. warning::
	The command `fingerprint` reads the fingerprint over the network without
	any protection. Before you trust it, verify it through a trusted channel,
	e.g. on the target itself.

license
"""""""
Show active licenses on device

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 license onlineinfo
	OrderNo.;Instances;Status;License
	TC1000;CPU;Valid;TC3 ADS
	TC1100;CPU;Valid;TC3 IO
	TC1200;CPU;Valid;TC3 PLC

Read platformid from device

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 license platformid
	50

Read systemid from device

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 license systemid
	95EEFDE0-0392-1452-275F-1BF9ACCB924E

Read volume licence number from device

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 license volumeno
	123456

netid
"""""
Read the AmsNetId from a remote TwinCAT router

.. code-block:: shell

	$ adstool 192.168.0.231 netid

pciscan
"""""""
List PCI CCAT devices:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 pciscan 0x15EC5000
	PCI devices found: 2
	3:0 @ 0x4028629004
	7:0 @ 0x4026531852

plc
"""
Read the value of the symbol described by <name> and print it to stdout.

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 plc read-symbol "MAIN.nNum1"

Write the <value> to the symbol described by <name>

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 plc write-symbol "MAIN.nNum1" 10
	$ adstool 5.24.37.144.1.1 plc write-symbol "MAIN.nNum1" 0xA

Write PLC symbol information into an out.json file

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 plc show-symbols > out.json

raw
"""
Read 10 bytes from TC3 PLC index group 0x4040 offset 0x1 into a file:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1:851 raw --read=10 "0x4040" "0x1" > read.bin

Write data from file to TC3 PLC index group 0x4040 offset 0x1:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 raw "0x4040" "0x1" < read.bin

Write data from write.bin to TC3 PLC index group 0xF003 offset 0x0 and read result into read.bin:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 raw --read=4 "0xF003" "0x0" < write.bin > read.bin

registry
""""""""
Write registry key to stdout.

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 registry export 'HKEY_LOCAL_MACHINE\Software\Beckhoff\TwinCAT3'

Import registry settings from a file, which was exported with RegEdit.exe on Windows

.. code-block:: shell

	$ dos2unix < file.reg | adstool 5.24.37.144.1.1 registry import

rtime
"""""
Read maximum rtime latency

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 rtime read-latency
	6

Read maximum rtime latency and reset:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 rtime reset-latency
	6
	$ adstool 5.24.37.144.1.1 rtime read-latency
	1

Isolate all but one core

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 rtime set-shared-cores 1

Set all cores as shared core

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 rtime set-shared-cores 0xffffffff

startprocess
""""""""""""
List all files with details from the /var/log folder and write the result to /tmp/output.txt

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 startprocess --directory=/var/log /usr/bin/ls "-l --all > /tmp/output.txt"

state
"""""
Check if TwinCAT is in RUN:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 state
	5

Switch TwinCAT to CONFIG mode by requesting RECONFIG (16).

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 state 16
	$ adstool 5.24.37.144.1.1 --retry=60 state --compare CONFIG

Wait about one minute for TwinCAT to report either RUN or CONFIG mode:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 --retry=60 state --compare CONFIG RUN

sysserv
"""""""
Trigger a reconfiguration and wait up to 30 seconds for its completion:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 sysserv reconfig

Wait up to two minutes for the reconfiguration to complete:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 sysserv reconfig --timeout=120

var
"""
Read number as decimal:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 var --type=DWORD "MAIN.nNum1"
	10

Read string:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 var --type=STRING "MAIN.sString1"
	Hello World!

Write a number:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 var --type=DWORD "MAIN.nNum1" "100"

Write a hexvalue:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 var --type=DWORD "MAIN.nNum1" "0x64"

Write string:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 var --type=STRING "MAIN.sString1" "Hello World!"
	$ adstool 5.24.37.144.1.1 var --type=STRING "MAIN.sString1"
	Hello World!

Use quotes to write special characters:

.. code-block:: shell

	$ adstool 5.24.37.144.1.1 var --type=STRING "MAIN.sString1" "\"Hello World\""
	$ adstool 5.24.37.144.1.1 var --type=STRING "MAIN.sString1"
	"Hello World!"
