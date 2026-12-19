<?php

use App\Http\Controllers\UserController;
use Illuminate\Support\Facades\Route;

Route::get('/users/{id}', [UserController::class, 'show']);
Route::post('/users', [UserController::class, 'audit']);
Route::match(['get', 'post'], '/users/search', [UserController::class, 'show']);
Route::view('/welcome', 'welcome');
Route::redirect('/old', '/new');
