@echo off
cd /d "%~dp0"
tools\premake5 %* vs2022
