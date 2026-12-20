@echo off
rem Hear the readers in the recordings and mark the bad ones: double-click, keep this window open.
set PYTHONHOME=
set PYTHONPATH=
set PYTHON_HOME=
"%~dp0..\dist\trial-train\venv\Scripts\python.exe" -X utf8 -W ignore "%~dp0readers.py" %*
if errorlevel 1 pause
