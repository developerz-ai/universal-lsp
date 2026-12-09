<?php

namespace App\Http\Controllers;

use App\Models\User;
use Psr\Log\LoggerInterface as Logger;
use Countable, Stringable;
use ArrayAccess as Access;
use function App\Support\format as fmt;
use App\Models\{Order, Invoice as Bill};

require 'bootstrap';
use Symfony\Component\Routing\Attribute\Route;

class UserRepo
{
    public function find(int $id): User
    {
        return new User($id);
    }
}

class UserController
{
    private UserRepo $repo;

    public function __construct(UserRepo $repo)
    {
        $this->repo = $repo;
    }

    #[Route('/users/{id}', methods: ['GET'])]
    public function show(int $id): User
    {
        $fresh = new UserRepo();
        $fresh->find($id);
        return $this->repo->find($id);
    }

    public function audit(User $user): void
    {
        $count = 0;
        $count = $count + 1;
        $this->show($user->id);
    }
}

Route::get('/users/{id}', [UserController::class, 'show']);
Route::post('/users', [UserController::class, 'audit']);
Route::match(['get', 'post'], '/users/search', [UserController::class, 'show']);
