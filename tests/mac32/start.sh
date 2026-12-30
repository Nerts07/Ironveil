#!/bin/bash
# A start script in the form of those in Valve's old Mac games, for scripts/test-oldmac.sh. It starts our test triangle.
# Ironveil looks for the line with GAMEROOT and GAMEEXE, see app/Sources/IronveilCore/StartScript.swift.

GAMEROOT=$(cd "${0%/*}" && echo $PWD)

UNAME=`uname`
if [ "$UNAME" == "Darwin" ]; then
   export DYLD_LIBRARY_PATH="${GAMEROOT}":$DYLD_LIBRARY_PATH
elif [ "$UNAME" == "Linux" ]; then
   export LD_LIBRARY_PATH="${GAMEROOT}":$LD_LIBRARY_PATH
fi

if [ -z $GAMEEXE ]; then
	if [ "$UNAME" == "Darwin" ]; then
	  GAMEEXE=triangle_osx
	elif [ "$UNAME" == "Linux" ]; then
	  GAMEEXE=triangle_linux
	fi
fi

ulimit -n 2048
cd "$GAMEROOT"

STATUS=42
while [ $STATUS -eq 42 ]; do
	if [ "${DEBUGGER}" == "lldb" ]; then
		${DEBUGGER} -- "${GAMEROOT}"/${GAMEEXE} "$@"
	else
		${DEBUGGER} "${GAMEROOT}"/${GAMEEXE} "$@"
	fi
	STATUS=$?
done
exit $STATUS
